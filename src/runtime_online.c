// SPDX-License-Identifier: GPL-2.0-or-later
/* Online play (opt-in, SANCTUARY_ONLINE=1): the game signs in to a private server instead of PSN
 * and Demonware, and runs its own matchmaking and co-op against it.
 *
 *   SANCTUARY_ONLINE_SERVER=host   the machine running the PSN master and the Demonware server
 *   SANCTUARY_ONLINE_NAME=name     the player's name: 3-16 letters, digits, '_' or '-'
 *
 * Everything else is the game's: this file only answers the PSN side of it.
 *   - sign-in: the master's TCP protocol (login, token, keepalive), kept open while the game runs;
 *   - NpManager/NpAuth: a signed-in account and the identity token the Demonware server checks;
 *   - NpWebApi: friends, presence and sessions, as plain HTTP to the master;
 *   - Http: the one Demonware title-auth request;
 *   - Resolver: the game's Demonware host names become the server.
 * Sockets are runtime_net.c's. Imports not listed here keep their offline answers. No TLS.
 *   - InvitationDialog and the server's invitation pushes: inviting a friend and joining.
 * Not done: other push events (a friend's new game shows after the next sign-in).
 *
 * Provenance. The master protocol and its field numbers are those of shadNet/rpcsn's shadnet.proto
 * (GPL-2.0-or-later, rpcsn and shadNet projects). The identity token, the title-auth verifier
 * replacement and its offsets come from the Diablo III online hooks of d3pc (GPL-2.0-or-later),
 * as proposed in SanctuaryPort pull request 122; the 01.47 offsets were found for this port.
 * PS4 structure layouts and error codes follow shadPS4 (GPL-2.0-or-later). Which calls the game
 * makes was established by tracing it; this is a new implementation of those calls. */
#define _GNU_SOURCE
#include "runtime.h"
#include "session_image.h"
#include "gpu/sanctuarygpu.h"
#include <ctype.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <libavutil/base64.h>
#include <libavutil/hmac.h>
#include <libavutil/mem.h>
#include <libavutil/sha.h>
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#define MSG_NOSIGNAL 0
#else
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
typedef int SOCKET;
#define INVALID_SOCKET (-1)
#define closesocket close
#endif

#define MASTER_PORT 31313
#define WEBAPI_PORT 31315
#define TITLEAUTH_PORT 31316
#define DISCOVERY_PORT 31317 /* the game asks 3074; patched below */
#define MAX_REPLY (2u<<20)
#define KEEPALIVE_SECONDS 30

#define NP_INVALID_ARGUMENT ((int32_t)0x80550003)
#define NP_SIGNED_OUT ((int32_t)0x80550006)
#define NP_USER_NOT_FOUND ((int32_t)0x80550007)
#define NP_AUTH_INVALID_ARGUMENT ((int32_t)0x80550301)
#define NP_AUTH_SERVICE_END ((int32_t)0x80550304)
#define WEBAPI_INVALID_ARGUMENT ((int32_t)0x80552902)
#define WEBAPI_REQUEST_NOT_FOUND ((int32_t)0x80552907)
#define HTTP_NETWORK ((int32_t)0x80431063)
#define HTTP_INVALID_ID ((int32_t)0x80431100)
#define HTTP_INVALID_VALUE ((int32_t)0x804311fe)
#define HTTP_BEFORE_SEND ((int32_t)0x80431065)
#define HTTP_PARSE_NOT_FOUND ((int32_t)0x80432025)
#define NET_UNREACHABLE ((int32_t)0x80410133)
#define USER_ID 1

static char server_name[256], player_name[17], serial[16];
static struct in_addr server_address;
static pthread_mutex_t lock=PTHREAD_MUTEX_INITIALIZER;
static char bearer[65];          /* the live master session's token; empty while signed out */
static uint64_t account_id;
static int signed_in_once, verifier_installed;

int runtime_online_enabled(void) {
    static int v=-1;
    if (v<0) { const char *e=getenv("SANCTUARY_ONLINE"); v=e && e[0]=='1'; }
    return v;
}
/* The multiplayer name once signed in, or NULL: Demonware compares it with the game's user name. */
const char *runtime_online_name(void) { return signed_in_once ? player_name : NULL; }
static int session(char out[65], uint64_t *account) {
    pthread_mutex_lock(&lock);
    if (out) memcpy(out,bearer,65);
    if (account) *account=account_id;
    const int ok=bearer[0]!=0;
    pthread_mutex_unlock(&lock);
    return ok;
}

/* ---- TCP ---- */
static void set_timeout(SOCKET s, int seconds) {
#ifdef _WIN32
    DWORD t=(DWORD)seconds*1000;
#else
    struct timeval t={seconds,0};
#endif
    setsockopt(s,SOL_SOCKET,SO_RCVTIMEO,(const char *)&t,sizeof(t));
    setsockopt(s,SOL_SOCKET,SO_SNDTIMEO,(const char *)&t,sizeof(t));
}
static void set_blocking(SOCKET s, int on) {
#ifdef _WIN32
    u_long v=!on; ioctlsocket(s,FIONBIO,&v);
#else
    const int f=fcntl(s,F_GETFL); fcntl(s,F_SETFL,on ? f&~O_NONBLOCK : f|O_NONBLOCK);
#endif
}
/* Whether the socket is ready for `events` (or failed) in time; -1 on error. Not select(): the game's
 * open files can push a descriptor past FD_SETSIZE. */
static int wait_for(SOCKET s, short events, int milliseconds) {
#ifdef _WIN32
    WSAPOLLFD p={s,events,0};
    return WSAPoll(&p,1,milliseconds);
#else
    struct pollfd p={s,events,0};
    return poll(&p,1,milliseconds);
#endif
}
/* The socket timeouts do not bound connect() everywhere: it runs non-blocking, for 5 seconds. */
static int connect_in_time(SOCKET s, const struct sockaddr_in *a) {
    set_blocking(s,0);
    int ok=connect(s,(const struct sockaddr *)a,sizeof(*a))==0;
    if (!ok) {
        int error=0; socklen_t n=sizeof(error);
        ok=wait_for(s,POLLOUT,5000)>0 && getsockopt(s,SOL_SOCKET,SO_ERROR,(char *)&error,&n)==0 && !error;
    }
    set_blocking(s,1);
    return ok;
}
static SOCKET connect_server(uint16_t port, int timeout) {
    struct sockaddr_in a={0};
    a.sin_family=AF_INET; a.sin_port=htons(port); a.sin_addr=server_address;
    SOCKET s=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
    if (s==INVALID_SOCKET) return s;
    set_timeout(s,timeout);
    if (!connect_in_time(s,&a)) { closesocket(s); return INVALID_SOCKET; }
    return s;
}
static int send_all(SOCKET s, const void *data, size_t size) {
    const char *p=data;
    while (size) {
        const int n=(int)send(s,p,(int)(size>65536 ? 65536 : size),MSG_NOSIGNAL);
        if (n<=0) return -1;
        p+=n; size-=(size_t)n;
    }
    return 0;
}
static int recv_all(SOCKET s, void *data, size_t size) {
    char *p=data;
    while (size) {
        const int n=(int)recv(s,p,(int)size,0);
        if (n<=0) return -1;
        p+=n; size-=(size_t)n;
    }
    return 0;
}

/* ---- The master's protocol: 15-byte header {kind, command, size, id}, then for replies a status
 * byte and, with a body, {length, protobuf}. All little-endian. ---- */
enum { KIND_REQUEST, KIND_REPLY, KIND_NOTIFICATION, KIND_HELLO };
enum { CMD_LOGIN=0, CMD_KEEPALIVE=13, CMD_PUSH_EVENT=17, CMD_GET_TOKEN=39 };
typedef struct { uint8_t data[512]; size_t size; } Buffer;
static void pb_string(Buffer *b, int field, const char *text) {
    const size_t n=strlen(text);
    if (n>127 || b->size+n+2>sizeof(b->data)) return; /* one-byte length */
    b->data[b->size++]=(uint8_t)(field<<3|2);
    b->data[b->size++]=(uint8_t)n;
    memcpy(b->data+b->size,text,n); b->size+=n;
}
static int pb_varint(const uint8_t **p, const uint8_t *end, uint64_t *out) {
    *out=0;
    for (int shift=0;shift<64 && *p<end;shift+=7) {
        const uint8_t c=*(*p)++;
        *out|=(uint64_t)(c&0x7f)<<shift;
        if (!(c&0x80)) return 0;
    }
    return -1;
}
/* The fields of GetTokenReply {token=1, user_id=2, npid=3}; others are skipped. */
static int parse_token(const uint8_t *p, size_t size, char token[65], uint64_t *account) {
    const uint8_t *end=p+size;
    token[0]=0; *account=0;
    while (p<end) {
        uint64_t key, v;
        if (pb_varint(&p,end,&key) || pb_varint(&p,end,&v)) return -1;
        if ((key&7)==2) {
            if (v>(uint64_t)(end-p)) return -1;
            if (key>>3==1 && v==64) { memcpy(token,p,64); token[64]=0; }
            p+=v;
        } else if ((key&7)!=0) return -1;
        else if (key>>3==2) *account=v;
    }
    for (const char *c=token;*c;++c) if (!isxdigit((unsigned char)*c)) return -1;
    return strlen(token)==64 && *account ? 0 : -1;
}
static int send_packet(SOCKET s, uint16_t command, uint64_t id, const Buffer *body) {
    uint8_t p[15+4+sizeof(body->data)];
    const uint32_t inner=body ? (uint32_t)body->size : 0, total=15+(body ? 4+inner : 0);
    p[0]=KIND_REQUEST; memcpy(p+1,&command,2); memcpy(p+3,&total,4); memcpy(p+7,&id,8);
    if (body) { memcpy(p+15,&inner,4); memcpy(p+19,body->data,inner); }
    return send_all(s,p,total);
}
/* One packet; its body (at most `capacity` bytes kept) and kind/command. */
static int read_packet(SOCKET s, uint8_t *kind, uint16_t *command, uint8_t *body, size_t capacity, size_t *size) {
    uint8_t h[15]; uint32_t total;
    if (recv_all(s,h,sizeof(h))) return -1;
    memcpy(&total,h+3,4); *kind=h[0]; memcpy(command,h+1,2);
    if (total<15 || total>256*1024) return -1;
    size_t left=total-15; *size=left<capacity ? left : capacity;
    if (recv_all(s,body,*size)) return -1;
    for (left-=*size;left;) {
        uint8_t skip[1024]; const size_t n=left<sizeof(skip) ? left : sizeof(skip);
        if (recv_all(s,skip,n)) return -1;
        left-=n;
    }
    return 0;
}
static int request(SOCKET s, uint16_t command, uint64_t id, const Buffer *b, uint8_t *body, size_t capacity, size_t *size) {
    if (send_packet(s,command,id,b)) return -1;
    for (int i=0;i<64;++i) {
        uint8_t kind; uint16_t got;
        if (read_packet(s,&kind,&got,body,capacity,size)) return -1;
        if (kind==KIND_REPLY && got==command) return *size ? body[0] : -1;
    }
    return -1;
}
static const char *login_error(int status) {
    switch (status) {
    case 3: return "the server refused this game or name";
    case 5: return "unknown account";
    case 6: return "this name is already signed in";
    case -1: return "no answer";
    default: return "refused";
    }
}
static SOCKET sign_in(void) {
    uint8_t body[1024]; size_t size;
    SOCKET s=connect_server(MASTER_PORT,5);
    if (s==INVALID_SOCKET) { printf("Online: cannot reach %s:%d\n",server_name,MASTER_PORT); return s; }
    Buffer login={.size=0};
    /* One title on the server: CUSA00243 (same game, same 01.47 code, saves kept as CUSA00242's)
     * signs in as CUSA00242, so both releases meet in the same games. */
    pb_string(&login,1,player_name); pb_string(&login,4,strcmp(serial,"CUSA00243") ? serial : "CUSA00242");
    int status=request(s,CMD_LOGIN,1,&login,body,sizeof(body),&size);
    if (status==0) {
        char token[65]; uint64_t account; uint32_t inner;
        status=request(s,CMD_GET_TOKEN,2,NULL,body,sizeof(body),&size);
        if (status==0) {
            status=-1;
            if (size>=5) {
                memcpy(&inner,body+1,4);
                if (inner<=size-5 && !parse_token(body+5,inner,token,&account)) {
                    pthread_mutex_lock(&lock);
                    memcpy(bearer,token,65); account_id=account;
                    pthread_mutex_unlock(&lock);
                    status=0;
                }
            }
        }
    }
    if (status) { printf("Online: sign-in failed: %s\n",login_error(status)); closesocket(s); return INVALID_SOCKET; }
    printf("Online: signed in to %s as %s\n",server_name,player_name); fflush(stdout);
    return s;
}
static void push_event(const uint8_t *body, size_t size);
/* Keeps the session: a request now and then, and a new sign-in after a lost connection. Of the
 * server's notifications, invitations are kept (push_event); the others are dropped. */
static void *session_thread(void *arg) {
    SOCKET s=(SOCKET)(intptr_t)arg;
    uint64_t id=3;
    time_t last=time(NULL);
    for (;;) {
        if (s==INVALID_SOCKET) {
            struct timespec pause={5,0}; nanosleep(&pause,NULL);
            s=sign_in(); last=time(NULL);
            continue;
        }
        const int ready=wait_for(s,POLLIN,5000);
        int lost=ready<0;
        if (ready>0) {
            static uint8_t body[64*1024]; /* this thread's only */
            uint8_t kind; uint16_t command; size_t size;
            lost=read_packet(s,&kind,&command,body,sizeof(body),&size)!=0;
            if (!lost && kind==KIND_NOTIFICATION && command==CMD_PUSH_EVENT) push_event(body,size);
        }
        if (!lost && time(NULL)-last>=KEEPALIVE_SECONDS) { last=time(NULL); lost=send_packet(s,CMD_KEEPALIVE,id++,NULL)!=0; }
        if (lost) {
            closesocket(s); s=INVALID_SOCKET;
            pthread_mutex_lock(&lock); bearer[0]=0; pthread_mutex_unlock(&lock);
            printf("Online: connection to %s lost; signing in again\n",server_name); fflush(stdout);
        }
    }
    return NULL;
}

/* ---- HTTP/1.0: one request per connection, so the reply ends with the connection ---- */
typedef struct { int status; char *headers; size_t header_size; char *body; size_t body_size, read; } Reply;
static void free_reply(Reply *r) { free(r->headers); free(r->body); memset(r,0,sizeof(*r)); }
/* The Content-Length of a reply's headers, or -1: the connection's end then ends the body. */
static int64_t content_length(const char *headers) {
    for (const char *line=strchr(headers,'\n');line;line=strchr(line+1,'\n')) {
        static const char name[]="content-length:";
        size_t i=0;
        while (name[i] && tolower((unsigned char)line[1+i])==name[i]) ++i;
        if (!name[i]) return strtoll(line+1+i,NULL,10);
    }
    return -1;
}
static int http_exchange(uint16_t port, const char *method, const char *path, const char *headers,
                         const void *data, size_t size, Reply *out) {
    free_reply(out); /* of an earlier send */
    const size_t capacity=strlen(path)+strlen(headers)+512;
    char *head=malloc(capacity), *raw=NULL;
    if (!head) return -1;
    const int n=snprintf(head,capacity,"%s %s HTTP/1.0\r\nHost: %s:%u\r\nUser-Agent: SanctuaryPort\r\n"
        "Content-Length: %llu\r\n%s\r\n",method,path,server_name,port,(unsigned long long)size,headers);
    int result=-1;
    SOCKET s=n>0 && (size_t)n<capacity ? connect_server(port,15) : INVALID_SOCKET;
    if (s!=INVALID_SOCKET && !send_all(s,head,(size_t)n) && (!size || !send_all(s,data,size))) {
        size_t have=0, room=0;
        for (;;) {
            if (have==room) {
                char *more=have<MAX_REPLY ? realloc(raw,(room=room ? room*2 : 8192)+1) : NULL;
                if (!more) break;
                raw=more;
            }
            const int got=(int)recv(s,raw+have,(int)(room-have),0);
            if (got<0) break;
            if (got>0) { have+=(size_t)got; continue; }
            raw[have]=0;
            char *end=strstr(raw,"\r\n\r\n");
            if (end && sscanf(raw,"HTTP/%*d.%*d %d",&out->status)==1) {
                out->header_size=(size_t)(end-raw)+4;
                out->body_size=have-out->header_size;
                out->headers=malloc(out->header_size+1); out->body=malloc(out->body_size+1);
                if (out->headers && out->body) {
                    memcpy(out->headers,raw,out->header_size); out->headers[out->header_size]=0;
                    memcpy(out->body,raw+out->header_size,out->body_size);
                    const int64_t length=content_length(out->headers);
                    result=length<0 || (uint64_t)length==out->body_size ? 0 : -1; /* cut short */
                }
                if (result) free_reply(out);
            }
            break;
        }
    }
    if (s!=INVALID_SOCKET) closesocket(s);
    free(raw); free(head);
    return result;
}

/* ---- Objects the game holds by number ---- */
typedef struct {
    int used, method;
    char *path, *headers;
    Reply reply;
    int sent;
} Request;
#define MAX_REQUESTS 64
#define REQUEST_IDS 0x2000 /* apart from the numbers runtime_services.c gives out */
static Request requests[MAX_REQUESTS];
static int new_request(const char *path) {
    for (int i=0;i<MAX_REQUESTS;++i) if (!requests[i].used) {
        memset(&requests[i],0,sizeof(requests[i]));
        requests[i].used=1; requests[i].path=strdup(path); requests[i].headers=strdup("");
        if (requests[i].path && requests[i].headers) return REQUEST_IDS+i;
        free(requests[i].path); free(requests[i].headers); requests[i].used=0;
        return 0;
    }
    return 0;
}
static Request *find_request(int64_t id) { return id>=REQUEST_IDS && id<REQUEST_IDS+MAX_REQUESTS && requests[id-REQUEST_IDS].used ? &requests[id-REQUEST_IDS] : NULL; }
static void delete_request(Request *r) { free_reply(&r->reply); free(r->path); free(r->headers); memset(r,0,sizeof(*r)); }
static int add_header(Request *r, const char *name, const char *value) {
    if (strpbrk(name,"\r\n:") || strpbrk(value,"\r\n")) return -1;
    const size_t old=strlen(r->headers), size=old+strlen(name)+strlen(value)+5;
    char *more=realloc(r->headers,size);
    if (!more) return -1;
    r->headers=more;
    snprintf(more+old,size-old,"%s: %s\r\n",name,value);
    return 0;
}
static int32_t read_reply(Reply *reply, void *out, uint64_t size) {
    const size_t left=reply->body_size-reply->read, n=size<left ? (size_t)size : left;
    if (n) memcpy(out,reply->body+reply->read,n);
    reply->read+=n;
    return (int32_t)n;
}

/* ---- NpManager: one signed-in account ---- */
typedef ABI void (*StateCallback)(int32_t user, int32_t state, void *arg);
static StateCallback state_callback; static void *state_argument; static int state_pending;
static ABI int32_t np_state(int32_t user, int32_t *state) {
    if (!state) return NP_INVALID_ARGUMENT;
    *state=user==USER_ID ? 2 : 1; /* SIGNED_IN, SIGNED_OUT */
    return 0;
}
static ABI int32_t np_register_toolkit(StateCallback cb, void *arg) {
    state_callback=cb; state_argument=arg; state_pending=cb!=NULL;
    return 0;
}
static ABI int32_t np_check_callback(void) {
    if (__atomic_exchange_n(&state_pending,0,__ATOMIC_ACQ_REL) && state_callback) state_callback(USER_ID,2,state_argument);
    return 0;
}
static ABI int32_t np_account_id(int32_t user, uint64_t *out) {
    if (!out) return NP_INVALID_ARGUMENT;
    if (user!=USER_ID) return NP_USER_NOT_FOUND;
    session(NULL,out);
    return 0;
}
static ABI int32_t np_user_by_account(uint64_t account, int32_t *user) {
    uint64_t mine;
    if (!user) return NP_INVALID_ARGUMENT;
    session(NULL,&mine);
    if (account!=mine) return NP_USER_NOT_FOUND;
    *user=USER_ID;
    return 0;
}
static ABI int32_t np_country(int32_t user, char *code) {
    if (!code) return NP_INVALID_ARGUMENT;
    if (user!=USER_ID) return NP_USER_NOT_FOUND;
    memcpy(code,"us\0",4);
    return 0;
}
static ABI int32_t np_available(int32_t request_id, int32_t user) { (void)request_id; return user==USER_ID ? 0 : NP_SIGNED_OUT; }
static ABI int32_t np_plus(int32_t request_id, const void *param, uint8_t *result) {
    (void)request_id;
    if (!param || !result) return NP_INVALID_ARGUMENT;
    result[0]=1; /* multiplayer allowed: the private server has no subscription */
    return 0;
}
static ABI int32_t np_parental(int32_t request_id, int32_t user, int8_t *age, uint8_t *info) {
    (void)request_id; (void)user;
    if (!age || !info) return NP_INVALID_ARGUMENT;
    *age=18; memset(info,0,3); /* no content, chat or user content restriction */
    return 0;
}
static ABI int32_t np_poll(int32_t request_id, int32_t *result) {
    (void)request_id;
    if (!result) return NP_INVALID_ARGUMENT;
    *result=session(NULL,NULL) ? 0 : NP_SIGNED_OUT;
    return 0;
}

/* ---- NpAuth: the identity token. Not a Sony one: the server issued the session, and the token is
 * signed with it (HS256), so it ends with the connection. ---- */
static int hmac_sha256(const char *key, const void *data, size_t size, uint8_t out[32]) {
    AVHMAC *h=av_hmac_alloc(AV_HMAC_SHA256);
    if (!h) return -1;
    const int n=av_hmac_calc(h,data,(unsigned)size,(const uint8_t *)key,(unsigned)strlen(key),out,32);
    av_hmac_free(h);
    return n==32 ? 0 : -1;
}
static int sha256(const void *data, size_t size, uint8_t out[32]) {
    struct AVSHA *h=av_sha_alloc();
    if (!h) return -1;
    av_sha_init(h,256); av_sha_update(h,data,size); av_sha_final(h,out);
    av_free(h);
    return 0;
}
static void hex_text(const uint8_t *data, size_t size, char *out) {
    for (size_t i=0;i<size;++i) sprintf(out+2*i,"%02x",data[i]);
}
static int base64url(const void *data, size_t size, char *out, size_t capacity) {
    if (!av_base64_encode(out,(int)capacity,data,(int)size)) return -1;
    for (char *c=out;*c;++c) {
        if (*c=='+') *c='-'; else if (*c=='/') *c='_';
        else if (*c=='=') { *c=0; break; }
    }
    return 0;
}
static int identity_token(char *out, size_t capacity, int64_t now) {
    char key[65], duid_source[32], duid[65], claims[512]; uint8_t digest[32]; uint64_t account;
    if (!session(key,&account)) return -1;
    snprintf(duid_source,sizeof(duid_source),"d3pc:%s",player_name);
    if (sha256(duid_source,strlen(duid_source),digest)) return -1;
    hex_text(digest,32,duid);
    snprintf(claims,sizeof(claims),"{\"d3pc_session\":\"%s\",\"duid\":\"%s\",\"env_iss_id\":256,\"exp\":%lld,"
        "\"iat\":%lld,\"iss\":\"d3pc\",\"name\":\"%s\",\"sub\":\"%llu\"}",key,duid,(long long)now+900,(long long)now,
        player_name,(unsigned long long)account);
    static const char header[]="{\"alg\":\"HS256\",\"typ\":\"JWT\"}";
    if (base64url(header,sizeof(header)-1,out,capacity)) return -1;
    strcat(out,".");
    size_t n=strlen(out);
    if (base64url(claims,strlen(claims),out+n,capacity-n)) return -1;
    if (hmac_sha256(key,out,strlen(out),digest)) return -1;
    strcat(out,".");
    n=strlen(out);
    return base64url(digest,32,out+n,capacity-n);
}
typedef struct { uint64_t size; int32_t user; uint32_t pad; const void *client, *secret; const char *scope; } IdTokenParam;
static ABI int32_t np_id_token(int32_t request_id, const IdTokenParam *param, char *token) {
    char text[2048];
    (void)request_id;
    if (!param || !token) return NP_AUTH_INVALID_ARGUMENT;
    if (param->size!=sizeof(*param) || param->user!=USER_ID) return NP_AUTH_INVALID_ARGUMENT;
    /* Without the verifier the game would refuse the server's answer anyway. */
    if (!verifier_installed || identity_token(text,sizeof(text),(int64_t)time(NULL))) return NP_AUTH_SERVICE_END;
    memset(token,0,4104); strcpy(token,text); /* char[4097], padded */
    return 0;
}
static ABI int32_t np_auth_poll(int32_t request_id, int32_t *result) {
    (void)request_id;
    if (!result) return NP_AUTH_INVALID_ARGUMENT;
    *result=verifier_installed && session(NULL,NULL) ? 0 : NP_AUTH_SERVICE_END;
    return 0;
}

/* ---- NpWebApi ---- */
typedef struct { uint64_t length; const char *type; } ContentParameter;
typedef struct { int32_t status; char *error; uint64_t error_size, data_size; } ResponseInfo;
static const char *const web_methods[]={"GET","POST","PUT","DELETE","PATCH"};
static ABI int32_t web_object(void) { static int id; return __atomic_add_fetch(&id,1,__ATOMIC_RELAXED); }
static ABI int32_t web_create(int32_t context, const char *group, const char *path, int32_t method,
                              const ContentParameter *content, int64_t *out) {
    (void)context; (void)group;
    if (!path || path[0]!='/' || strpbrk(path," \r\n") || method<0 || method>4 || !out) return WEBAPI_INVALID_ARGUMENT;
    pthread_mutex_lock(&lock);
    const int id=new_request(path);
    Request *r=find_request(id);
    if (r) { r->method=method; if (content && content->type) add_header(r,"Content-Type",content->type); }
    pthread_mutex_unlock(&lock);
    if (!r) return WEBAPI_REQUEST_NOT_FOUND;
    *out=id;
    return 0;
}
static ABI int32_t web_send(int64_t id, const void *data, uint64_t size, ResponseInfo *info) {
    char token[65];
    if (!session(token,NULL)) return NP_SIGNED_OUT;
    pthread_mutex_lock(&lock);
    Request *r=find_request(id);
    char authorization[80]; snprintf(authorization,sizeof(authorization),"Bearer %s",token);
    if (r && !r->sent) add_header(r,"Authorization",authorization);
    if (r) r->sent=1;
    pthread_mutex_unlock(&lock);
    if (!r) return WEBAPI_REQUEST_NOT_FOUND;
    /* The game owns the request until it deletes it, so it is used here without the lock. */
    if (http_exchange(WEBAPI_PORT,web_methods[r->method],r->path,r->headers,data,(size_t)size,&r->reply)) {
        printf("Online: WebAPI %s %s: no answer\n",web_methods[r->method],r->path);
        return HTTP_NETWORK;
    }
    const int status=r->reply.status;
    if (info) {
        info->status=status; info->data_size=r->reply.body_size;
        if (status>=400 && info->error && info->error_size) {
            const size_t n=r->reply.body_size<info->error_size-1 ? r->reply.body_size : info->error_size-1;
            memcpy(info->error,r->reply.body,n); info->error[n]=0;
        }
    }
    if (status<400) return 0;
    printf("Online: WebAPI %s %s: status %d\n",web_methods[r->method],r->path,status);
    return (int32_t)(0x82000000u|(uint32_t)status);
}
static ABI int32_t web_read(int64_t id, void *out, uint64_t size) {
    Request *r=find_request(id);
    if (!out || !size) return WEBAPI_INVALID_ARGUMENT;
    return r ? read_reply(&r->reply,out,size) : WEBAPI_REQUEST_NOT_FOUND;
}
static ABI int32_t web_delete(int64_t id) {
    pthread_mutex_lock(&lock);
    Request *r=find_request(id);
    if (r) delete_request(r);
    pthread_mutex_unlock(&lock);
    return r ? 0 : WEBAPI_REQUEST_NOT_FOUND;
}

/* ---- Http: only the Demonware title-auth POST goes anywhere ---- */
static int suffix(const char *text, const char *end) { const size_t a=strlen(text), b=strlen(end); return a>=b && !strcmp(text+a-b,end); }
static ABI int32_t http_create(int32_t connection, const char *method, const char *url, uint64_t length) {
    char host[128]="", path[256]="/";
    (void)connection; (void)length;
    if (!url) return HTTP_INVALID_VALUE;
    const char *start=strstr(url,"://");
    start=start ? start+3 : url;
    const size_t n=strcspn(start,":/");
    if (n<sizeof(host)) { memcpy(host,start,n); host[n]=0; }
    const char *slash=strchr(start,'/');
    if (slash) snprintf(path,sizeof(path),"%s",slash);
    pthread_mutex_lock(&lock);
    const int id=new_request(path);
    Request *r=find_request(id);
    if (r) r->method=!strncmp(host,"ammod-ps4-auth3.",16) && suffix(host,".demonware.net") && method && !strcmp(method,"POST") &&
        !strcmp(path,"/auth/");
    pthread_mutex_unlock(&lock);
    if (!r) return HTTP_NETWORK;
    if (!r->method) printf("Online: HTTP request to %s%s stays offline\n",host,path);
    return id;
}
static ABI int32_t http_header(int32_t id, const char *name, const char *value, int32_t mode) {
    (void)mode;
    Request *r=find_request(id);
    if (!name || !value) return HTTP_INVALID_VALUE;
    if (!r) return 0; /* a template's or connection's header: not needed */
    /* The game sets Content-Type twice. */
    return strstr(r->headers,name) || !add_header(r,name,value) ? 0 : HTTP_INVALID_VALUE;
}
static ABI int32_t http_send(int32_t id, const void *data, uint64_t size) {
    Request *r=find_request(id);
    if (!r) return HTTP_INVALID_ID;
    if (!r->method || http_exchange(TITLEAUTH_PORT,"POST",r->path,r->headers,data,(size_t)size,&r->reply)) return HTTP_NETWORK;
    printf("Online: title auth answered %d\n",r->reply.status);
    r->sent=1;
    return 0;
}
static ABI int32_t http_status(int32_t id, int32_t *status) {
    Request *r=find_request(id);
    if (!status) return HTTP_INVALID_VALUE;
    if (!r) return HTTP_INVALID_ID;
    if (!r->sent) return HTTP_BEFORE_SEND;
    *status=r->reply.status;
    return 0;
}
static ABI int32_t http_length(int32_t id, int32_t *result, uint64_t *length) {
    Request *r=find_request(id);
    if (!result || !length) return HTTP_INVALID_VALUE;
    if (!r) return HTTP_INVALID_ID;
    if (!r->sent) return HTTP_BEFORE_SEND;
    *result=0; *length=r->reply.body_size; /* CONTENTLEN_EXIST */
    return 0;
}
static ABI int32_t http_read(int32_t id, void *out, uint64_t size) {
    Request *r=find_request(id);
    if (!out) return HTTP_INVALID_VALUE;
    if (!r) return HTTP_INVALID_ID;
    return r->sent ? read_reply(&r->reply,out,size) : HTTP_BEFORE_SEND;
}
static ABI int32_t http_all_headers(int32_t id, char **headers, uint64_t *size) {
    Request *r=find_request(id);
    if (!headers || !size) return HTTP_INVALID_VALUE;
    if (!r) return HTTP_INVALID_ID;
    if (!r->sent) return HTTP_BEFORE_SEND;
    *headers=r->reply.headers; *size=r->reply.header_size;
    return 0;
}
static ABI int32_t http_parse_header(const char *headers, uint64_t size, const char *field, const char **value, uint64_t *length) {
    if (!headers || !field || !value || !length) return HTTP_INVALID_VALUE;
    const size_t n=strlen(field);
    const char *end=headers+size;
    for (const char *line=headers;line<end;) {
        const char *next=memchr(line,'\n',(size_t)(end-line));
        next=next ? next : end;
        size_t i=0;
        while (i<n && line+i<next && tolower((unsigned char)line[i])==tolower((unsigned char)field[i])) ++i;
        if (i==n && line+n<next && line[n]==':') {
            const char *v=line+n+1, *stop=next;
            while (v<stop && (*v==' ' || *v=='\t')) ++v;
            while (stop>v && (stop[-1]=='\r' || stop[-1]==' ')) --stop;
            *value=v; *length=(uint64_t)(stop-v);
            return (int32_t)(next-headers)+(next<end);
        }
        line=next<end ? next+1 : end;
    }
    return HTTP_PARSE_NOT_FOUND;
}
static ABI int32_t http_delete(int32_t id) {
    pthread_mutex_lock(&lock);
    Request *r=find_request(id);
    if (r) delete_request(r);
    pthread_mutex_unlock(&lock);
    return 0;
}

/* ---- Resolver: Demonware's lobby and discovery names are the server; nothing else resolves ---- */
static ABI int32_t resolve_name(int32_t id, const char *name, uint32_t *address, int32_t timeout, int32_t retries, int32_t flags) {
    (void)id; (void)timeout; (void)retries; (void)flags;
    if (!name || !address || !suffix(name,".demonware.net") ||
        (strncmp(name,"ammod-ps4-lobby.",16) && strncmp(name,"stun.",5))) {
        printf("Online: host name %s not resolved\n",name ? name : "(null)");
        return NET_UNREACHABLE;
    }
    *address=server_address.s_addr;
    return 0;
}

/* ---- The game's image: it checks the title-auth answer against Blizzard's key, so the check is
 * replaced by one for this server's signature; and it sends discovery to a fixed port. Only in
 * memory, and only where the code is exactly the known one. ---- */
static const struct { const char *version, *verifier_hash; uint64_t verifier, port; } known[]={
    {"01.46","088d87a6cf77d7b1098bab8722e6392847555f866ac5e7985f8d618471e3c5fd",0xde4db0,0xe75ddc},
    {"01.47","f2d37de1b0b215961ae2759c700806a9a697f1a2dca0cfd3cbaa216637bbfd01",0xde5030,0xe7605c},
};
#define VERIFIER_BYTES 64
static const uint8_t port_code[6]={0x66,0xc7,0x43,0x20,0x02,0x0c}; /* mov word [rbx+0x20], htons(3074) */
/* auth+0x160: the HTTP object, whose method 5 reads a reply header; auth+0x174: the reply's text. */
static ABI int32_t verify_answer(uint8_t *auth) {
    typedef ABI int32_t (*GetHeader)(void *, const char *, char *, uint32_t);
    char signature[65]="", expected[65], key[65]; uint8_t digest[32];
    void *http; void **methods;
    memcpy(&http,auth+0x160,sizeof(http));
    memcpy(&methods,http,sizeof(methods));
    if (!(((GetHeader)methods[5])(http,"X-D3-Signature",signature,sizeof(signature))&0xff)) return 0;
    const char *text=(const char *)auth+0x174;
    if (!session(key,NULL) || hmac_sha256(key,text,strnlen(text,0x1400),digest)) return 0;
    hex_text(digest,32,expected);
    unsigned difference=0;
    for (int i=0;i<64;++i) difference|=(unsigned)(expected[i]^tolower((unsigned char)signature[i]));
    if (difference) printf("Online: the title-auth answer's signature is wrong\n");
    return difference==0;
}
void runtime_online_patch(uint8_t *image, uint64_t size) {
    /* CUSA00242 and CUSA00243 share these builds: 01.47's verifier and discovery code are the same
     * bytes in both (the hash below decides). 1.00 has no X-Signature check at all: not supported. */
    if (!signed_in_once || (strcmp(serial,"CUSA00242") && strcmp(serial,"CUSA00243"))) return;
    /* By the code alone: some dumps' param.sfo still names the version before the update. */
    for (size_t i=0;i<sizeof(known)/sizeof(*known);++i) {
        uint8_t digest[32]; char text[65];
        if (size<known[i].verifier+VERIFIER_BYTES || size<known[i].port+sizeof(port_code) ||
            sha256(image+known[i].verifier,VERIFIER_BYTES,digest)) continue;
        hex_text(digest,32,text);
        if (strcmp(text,known[i].verifier_hash) || memcmp(image+known[i].port,port_code,sizeof(port_code))) continue;
        uint8_t jump[14]={0xff,0x25,0,0,0,0}; /* jmp [rip] */
        const uint64_t target=(uint64_t)(uintptr_t)verify_answer;
        memcpy(jump+6,&target,8);
        memcpy(image+known[i].verifier,jump,sizeof(jump));
        image[known[i].port+4]=DISCOVERY_PORT&0xff; image[known[i].port+5]=DISCOVERY_PORT>>8;
        verifier_installed=1;
        printf("Online: title-auth check and discovery port set for %s %s\n",serial,known[i].version);
        return;
    }
    printf("Online: this build of %s is not known (01.46 or 01.47 needed): Demonware stays offline\n",serial);
}

/* The game reads this picture before it creates a PSN session and gives up without it
 * (0x80552e08): no session, so nobody can join through a friend. Some dumps lack the file. */
static void session_picture(const char *user) {
    static const char guest[]="/app0/Data/GameSessionImage.jpg";
    uint8_t status[256]; char path[512];
    if (!runtime_file_stat(guest,status)) return;
    if ((size_t)snprintf(path,sizeof(path),"%s/session_image.jpg",user)>=sizeof(path)) return;
    FILE *f=fopen(path,"wb");
    const int written=f && fwrite(session_image,1,sizeof(session_image),f)==sizeof(session_image);
    if ((f && fclose(f)) || !written || runtime_file_mount(guest,path)) printf("Online: cannot provide %s; sessions will fail\n",guest);
    else printf("Online: the game folder has no %s; using a plain picture\n",guest+6);
}
/* Signs in before the game starts; without a session everything stays offline. */
void runtime_online_configure(const char *game_serial, const char *user) {
    if (!runtime_online_enabled()) return;
    const char *host=getenv("SANCTUARY_ONLINE_SERVER"), *name=getenv("SANCTUARY_ONLINE_NAME");
    snprintf(serial,sizeof(serial),"%s",game_serial);
    size_t n=name ? strlen(name) : 0;
    int valid=n>=3 && n<=16 && isalpha((unsigned char)name[0]);
    for (size_t i=0;valid && i<n;++i) valid=isalnum((unsigned char)name[i]) || name[i]=='_' || name[i]=='-';
    if (!host || !*host || !valid) {
        puts("Online: set SANCTUARY_ONLINE_SERVER and SANCTUARY_ONLINE_NAME (3-16 letters, digits, '_' or '-', a letter first)");
        return;
    }
    snprintf(server_name,sizeof(server_name),"%s",host); memcpy(player_name,name,n+1);
#ifdef _WIN32
    WSADATA wsa; WSAStartup(MAKEWORD(2,2),&wsa);
#endif
    struct addrinfo hints={.ai_family=AF_INET,.ai_socktype=SOCK_STREAM}, *found=NULL;
    if (getaddrinfo(server_name,NULL,&hints,&found) || !found) { printf("Online: cannot find %s\n",server_name); return; }
    server_address=((struct sockaddr_in *)(void *)found->ai_addr)->sin_addr;
    freeaddrinfo(found);
    const SOCKET s=sign_in();
    if (s==INVALID_SOCKET) { puts("Online: offline play"); return; }
    pthread_t thread;
    if (pthread_create(&thread,NULL,session_thread,(void *)(intptr_t)s)) { closesocket(s); return; }
    pthread_detach(thread);
    signed_in_once=1;
    session_picture(user);
}

/* ---- Invitations ----
 * Sending: the pause menu's "Invite friends..." opens InvitationDialog with the game's session
 * (created through NpWebApi) and lets the player choose; the friends connected to the server are
 * offered in a list over the game, and the chosen one gets the server's invitation.
 * Receiving: the server pushes it on the master connection (notification 17); the player is asked
 * over the game, and joining marks it used and hands the game a SESSION_INVITATION system event,
 * as a PS4 does when an invitation is accepted from the system's notifications. */
#define DIALOG_NOT_INITIALIZED ((int32_t)0x80b80003)
#define DIALOG_NOT_FINISHED ((int32_t)0x80b80005)
#define DIALOG_BUSY ((int32_t)0x80b80006)
#define DIALOG_INVALID ((int32_t)0x80b8000b)
#define DIALOG_NULL ((int32_t)0x80b8000d)
#define EVENT_SESSION_INVITATION 0x10000002
#define MAX_FRIENDS 32
#define MAX_INVITES 8
typedef struct { char id[61], session[46], from[17]; uint64_t from_account; } Invite;
enum { SEND_IDLE, SEND_LOADING, SEND_LOADED, SEND_CHOOSING, SEND_SENDING, SEND_SENT };
enum { UI_NONE, UI_SEND, UI_ASK };
enum { ASK_NONE, ASK_SHOWN, ASK_ANSWERING };
static struct {
    pthread_mutex_t lock;
    int status, error, result; /* the dialog's: 0 none, 1 initialized, 2 running, 3 finished */
    int step, worker_ok, ui;
    char session[46], message[1025], friends[MAX_FRIENDS][17], to[MAX_INVITES][24];
    int friend_count, to_count;
    Invite waiting[MAX_INVITES], asked; /* received, and the one being asked about */
    int waiting_count, ask;
    uint8_t events[MAX_INVITES][176];   /* OrbisNpSessionInvitationEventParam, for the game */
    int event_count;
} inv={.lock=PTHREAD_MUTEX_INITIALIZER};

static int valid_name(const char *name, size_t n) {
    int ok=n>=3 && n<=16 && isalpha((unsigned char)name[0]);
    for (size_t i=0;ok && i<n;++i) ok=isalnum((unsigned char)name[i]) || name[i]=='_' || name[i]=='-';
    return ok;
}
/* A WebAPI call of our own (not the game's), with the session's token. The status, or -1. */
static int web_call(const char *method, const char *path, const char *json, Reply *reply) {
    char token[65], headers[160];
    if (!session(token,NULL)) return -1;
    snprintf(headers,sizeof(headers),"Authorization: Bearer %s\r\n%s",token,json ? "Content-Type: application/json\r\n" : "");
    if (http_exchange(WEBAPI_PORT,method,path,headers,json,json ? strlen(json) : 0,reply)) return -1;
    return reply->status;
}
static void json_text(char *out, size_t capacity, const char *text) {
    size_t n=0;
    for (const unsigned char *c=(const unsigned char *)text;*c && n+7<capacity;++c) {
        if (*c=='"' || *c=='\\') { out[n++]='\\'; out[n++]=(char)*c; }
        else if (*c<0x20) n+=(size_t)snprintf(out+n,capacity-n,"\\u%04x",*c);
        else out[n++]=(char)*c;
    }
    out[n]=0;
}
/* The friends connected to the server, from the friend list: every "onlineId" but ours. */
static void *load_friends(void *arg) {
    (void)arg;
    Reply reply={0};
    char names[MAX_FRIENDS][17]; int count=0;
    const int status=web_call("GET","/v1/users/me/friendList?limit=100",NULL,&reply);
    if (status==200 && reply.body) {
        static const char key[]="\"onlineId\":\"";
        for (const char *p=strstr(reply.body,key);p && count<MAX_FRIENDS;p=strstr(p,key)) {
            p+=sizeof(key)-1;
            const char *end=strchr(p,'"');
            if (!end) break;
            const size_t n=(size_t)(end-p);
            int known=!valid_name(p,n) || (n==strlen(player_name) && !memcmp(p,player_name,n));
            for (int i=0;!known && i<count;++i) known=strlen(names[i])==n && !memcmp(names[i],p,n);
            if (!known) { memcpy(names[count],p,n); names[count++][n]=0; }
            p=end;
        }
    }
    free_reply(&reply);
    printf("Online: friends connected: %d (%d)\n",count,status); fflush(stdout);
    pthread_mutex_lock(&inv.lock);
    memcpy(inv.friends,names,sizeof(names)); inv.friend_count=count;
    inv.worker_ok=status==200; inv.step=inv.status==2 ? SEND_LOADED : SEND_IDLE; /* or closed meanwhile */
    pthread_mutex_unlock(&inv.lock);
    return NULL;
}
static void *send_invitation(void *arg) {
    (void)arg;
    char path[96], body[2600], message[1025*2], *at=body;
    pthread_mutex_lock(&inv.lock);
    snprintf(path,sizeof(path),"/v1/sessions/%s/invitations",inv.session);
    json_text(message,sizeof(message),inv.message);
    at+=snprintf(at,sizeof(body)/2,"{\"to\":[");
    for (int i=0;i<inv.to_count;++i) at+=snprintf(at,32,"%s\"%s\"",i ? "," : "",inv.to[i]);
    snprintf(at,sizeof(body)-(size_t)(at-body),"],\"message\":\"%s\"}",message);
    pthread_mutex_unlock(&inv.lock);
    Reply reply={0};
    const int status=web_call("POST",path,body,&reply);
    free_reply(&reply);
    if (status!=204 && status!=200) printf("Online: invitation not sent (%d)\n",status);
    pthread_mutex_lock(&inv.lock);
    inv.worker_ok=status==204 || status==200; inv.step=inv.status==2 ? SEND_SENT : SEND_IDLE;
    pthread_mutex_unlock(&inv.lock);
    return NULL;
}
/* Runs work on its own thread, outside inv.lock: the network may be slow. */
static void start(void *(*work)(void *)) {
    pthread_t thread;
    if (!pthread_create(&thread,NULL,work,NULL)) pthread_detach(thread);
    else work(NULL);
}
static void dialog_finish(int error, int result) { inv.error=error; inv.result=result; inv.status=3; inv.step=SEND_IDLE; }
static ABI int32_t invitation_init(void) {
    pthread_mutex_lock(&inv.lock);
    const int ready=inv.status!=0;
    if (!ready) inv.status=1;
    pthread_mutex_unlock(&inv.lock);
    return ready ? (int32_t)0x80b80004 : 0; /* ALREADY_INITIALIZED */
}
static ABI int32_t invitation_term(void) {
    pthread_mutex_lock(&inv.lock);
    const int was=inv.status;
    if (inv.ui==UI_SEND) { sanctuarygpu_choice_end(); inv.ui=UI_NONE; }
    inv.status=0;
    if (inv.step!=SEND_LOADING && inv.step!=SEND_SENDING) inv.step=SEND_IDLE; /* else its worker ends it */
    pthread_mutex_unlock(&inv.lock);
    return was ? 0 : DIALOG_NOT_INITIALIZED;
}
/* OrbisInvitationDialogParam (144 bytes): size @48, mode @52 (1: send), user @56, data @72. Its
 * send data: message @0, session id @8, address type @16 (1: the game's account ids @24, their
 * count @32; 2: the player chooses). */
static ABI int32_t invitation_open(const uint8_t *param) {
    if (!param) return DIALOG_NULL;
    uint32_t size, mode; int32_t user; const uint8_t *data;
    memcpy(&size,param+48,4); memcpy(&mode,param+52,4); memcpy(&user,param+56,4); memcpy(&data,param+72,8);
    if (size!=144 || mode!=1 || user!=USER_ID) { /* receiving goes through the prompt */
        printf("Online: InvitationDialog mode %u not handled\n",mode); fflush(stdout);
        return DIALOG_INVALID;
    }
    if (!data) return DIALOG_NULL;
    const char *message, *session_id; const uint64_t *accounts; int32_t type; uint32_t count;
    memcpy(&message,data,8); memcpy(&session_id,data+8,8); memcpy(&type,data+16,4);
    memcpy(&accounts,data+24,8); memcpy(&count,data+32,4);
    if (!session_id) return DIALOG_NULL;
    const size_t n=strnlen(session_id,46);
    if (!n || n>45 || (type!=1 && type!=2) || (type==1 && (!accounts || !count || count>MAX_INVITES))) return DIALOG_INVALID;
    for (size_t i=0;i<n;++i) if (!isalnum((unsigned char)session_id[i]) && session_id[i]!='-') return DIALOG_INVALID;
    pthread_mutex_lock(&inv.lock);
    int32_t r=inv.status==0 ? DIALOG_NOT_INITIALIZED : inv.status==2 || inv.step!=SEND_IDLE ? DIALOG_BUSY : 0;
    if (!r) {
        memcpy(inv.session,session_id,n); inv.session[n]=0;
        snprintf(inv.message,sizeof(inv.message),"%s",message ? message : "");
        inv.status=2; inv.error=0; inv.result=1;
        inv.to_count=type==1 ? (int)count : 0;
        for (int i=0;i<inv.to_count;++i) snprintf(inv.to[i],sizeof(inv.to[i]),"%llu",(unsigned long long)accounts[i]);
        inv.step=type==1 ? SEND_SENDING : SEND_LOADING;
    }
    const int choose=type==2;
    pthread_mutex_unlock(&inv.lock);
    printf("Online: InvitationDialog for session %s (%s): %s\n",session_id,choose ? "the player chooses" : "the game's list",
           !r ? "open" : r==DIALOG_BUSY ? "busy" : "not initialized"); fflush(stdout);
    if (!r) start(choose ? load_friends : send_invitation);
    return r;
}
/* The invitation texts in the game's language (SANCTUARY_LANGUAGE, the PS4 system language code,
 * as runtime_services.c reads it); English for the others. */
enum { T_UNREACHABLE, T_NO_FRIENDS, T_INVITE, T_SENT_TO, T_SENT, T_NOT_SENT, T_JOINING, T_EXPIRED, T_FROM,
       T_JOIN, T_DECLINE, T_COUNT };
static const char *const english_words[T_COUNT]={
    "Could not reach the server","No friends are connected to the server","Invite a friend",
    "Invitation sent to %s","Invitations sent","The invitation could not be sent","Joining %s's game",
    "The invitation from %s has expired","Invitation from %s","Join their game","Decline"};
static const struct { int lang; const char *t[T_COUNT]; } invite_words[]={
    {17,{"Não foi possível conectar ao servidor","Nenhum amigo está conectado ao servidor","Convidar um amigo",
         "Convite enviado para %s","Convites enviados","Não foi possível enviar o convite","Entrando no jogo de %s",
         "O convite de %s expirou","Convite de %s","Entrar no jogo","Recusar"}},
    {7,{"Não foi possível ligar ao servidor","Nenhum amigo está ligado ao servidor","Convidar um amigo",
        "Convite enviado para %s","Convites enviados","Não foi possível enviar o convite","A entrar no jogo de %s",
        "O convite de %s expirou","Convite de %s","Entrar no jogo","Recusar"}},
    {3,{"No se pudo conectar con el servidor","No hay amigos conectados al servidor","Invitar a un amigo",
        "Invitación enviada a %s","Invitaciones enviadas","No se pudo enviar la invitación","Uniéndote a la partida de %s",
        "La invitación de %s ha caducado","Invitación de %s","Unirse a su partida","Rechazar"}},
    {20,{"No se pudo conectar con el servidor","No hay amigos conectados al servidor","Invitar a un amigo",
         "Invitación enviada a %s","Invitaciones enviadas","No se pudo enviar la invitación","Uniéndote a la partida de %s",
         "La invitación de %s expiró","Invitación de %s","Unirse a su partida","Rechazar"}},
    {2,{"Impossible de joindre le serveur","Aucun ami n'est connecté au serveur","Inviter un ami",
        "Invitation envoyée à %s","Invitations envoyées","L'invitation n'a pas pu être envoyée","Vous rejoignez la partie de %s",
        "L'invitation de %s a expiré","Invitation de %s","Rejoindre sa partie","Refuser"}},
    {4,{"Server nicht erreichbar","Keine Freunde mit dem Server verbunden","Freund einladen",
        "Einladung an %s gesendet","Einladungen gesendet","Die Einladung konnte nicht gesendet werden",
        "Du trittst dem Spiel von %s bei","Die Einladung von %s ist abgelaufen","Einladung von %s","Dem Spiel beitreten",
        "Ablehnen"}},
    {5,{"Impossibile raggiungere il server","Nessun amico è connesso al server","Invita un amico",
        "Invito inviato a %s","Inviti inviati","Impossibile inviare l'invito","Accesso alla partita di %s",
        "L'invito di %s è scaduto","Invito da %s","Unisciti alla partita","Rifiuta"}},
    {16,{"Nie można połączyć się z serwerem","Żaden znajomy nie jest połączony z serwerem","Zaproś znajomego",
         "Wysłano zaproszenie do: %s","Wysłano zaproszenia","Nie udało się wysłać zaproszenia","Dołączanie do gry: %s",
         "Zaproszenie od %s wygasło","Zaproszenie od %s","Dołącz do gry","Odrzuć"}},
    {8,{"Не удалось подключиться к серверу","Нет друзей, подключённых к серверу","Пригласить друга",
        "Приглашение отправлено: %s","Приглашения отправлены","Не удалось отправить приглашение","Подключение к игре %s",
        "Приглашение от %s истекло","Приглашение от %s","Присоединиться к игре","Отклонить"}},
};
static const char *word(int which) {
    const char *v=getenv("SANCTUARY_LANGUAGE");
    const int lang=v ? atoi(v) : 1;
    for (size_t i=0; i<sizeof(invite_words)/sizeof(invite_words[0]); ++i)
        if (invite_words[i].lang==lang) return invite_words[i].t[which];
    return english_words[which];
}
/* Polled by the game while the dialog runs: shows the list, then sends to the chosen friend. */
static ABI int32_t invitation_status(void) {
    void *(*work)(void *)=NULL;
    char text[192]="";
    pthread_mutex_lock(&inv.lock);
    if (inv.status==2) switch (inv.step) {
    case SEND_LOADED:
        if (!inv.worker_ok) { snprintf(text,sizeof(text),"%s",word(T_UNREACHABLE)); dialog_finish(HTTP_NETWORK,1); }
        else if (!inv.friend_count) { snprintf(text,sizeof(text),"%s",word(T_NO_FRIENDS)); dialog_finish(0,1); }
        else if (inv.ui==UI_NONE) {
            const char *names[MAX_FRIENDS];
            for (int i=0;i<inv.friend_count;++i) names[i]=inv.friends[i];
            if (sanctuarygpu_choice_begin(word(T_INVITE),names,NULL,inv.friend_count,0)) { inv.ui=UI_SEND; inv.step=SEND_CHOOSING; }
            else dialog_finish(0,1);
        }
        break;
    case SEND_CHOOSING: {
        const int choice=sanctuarygpu_choice_poll();
        if (choice==-1) break;
        inv.ui=UI_NONE;
        if (choice<0 || choice>=inv.friend_count) { dialog_finish(0,1); break; }
        snprintf(inv.to[0],sizeof(inv.to[0]),"%s",inv.friends[choice]); inv.to_count=1;
        inv.step=SEND_SENDING; work=send_invitation;
        break;
    }
    case SEND_SENT:
        if (inv.worker_ok && inv.to_count==1) snprintf(text,sizeof(text),word(T_SENT_TO),inv.to[0]);
        else if (inv.worker_ok) snprintf(text,sizeof(text),"%s",word(T_SENT));
        else snprintf(text,sizeof(text),"%s",word(T_NOT_SENT));
        dialog_finish(inv.worker_ok ? 0 : HTTP_NETWORK,inv.worker_ok ? 0 : 1);
        break;
    }
    const int status=inv.status;
    pthread_mutex_unlock(&inv.lock);
    if (text[0]) { sanctuarygpu_notice(text); printf("Online: %s\n",text); fflush(stdout); }
    if (work) start(work);
    return status;
}
/* OrbisInvitationDialogResult: callback @0, error @8, result @12 (0 sent, 1 cancelled),
 * sent users @16 (this build passes NULL). */
static ABI int32_t invitation_result(uint8_t *out) {
    pthread_mutex_lock(&inv.lock);
    const int32_t r=inv.status==0 ? DIALOG_NOT_INITIALIZED : inv.status!=3 ? DIALOG_NOT_FINISHED : !out ? DIALOG_NULL : 0;
    if (!r) { memcpy(out+8,&inv.error,4); memcpy(out+12,&inv.result,4); }
    pthread_mutex_unlock(&inv.lock);
    return r;
}

/* The master's notification 17, of the WebAPI's push events: length-prefixed strings {service,
 * (a zero), type, JSON, from, to}, a count of {key, value} pairs, then the two account ids. */
typedef struct { const uint8_t *p, *end; } Reader;
static int read_string(Reader *r, const char **text, uint32_t *size) {
    if (r->end-r->p<4) return -1;
    memcpy(size,r->p,4); r->p+=4;
    if (*size>(uint32_t)(r->end-r->p)) return -1;
    *text=(const char *)r->p; r->p+=*size;
    return 0;
}
static void copy_text(char *out, size_t capacity, const char *text, uint32_t size) {
    const size_t n=size<capacity-1 ? size : capacity-1;
    memcpy(out,text,n); out[n]=0;
}
static void push_event(const uint8_t *body, size_t size) {
    Reader r={body,body+size};
    const char *service, *type, *json, *from, *to, *key, *value; uint32_t service_size, type_size, json_size, from_size, to_size, key_size, value_size, pairs;
    if (read_string(&r,&service,&service_size) || r.end-r.p<4) return;
    r.p+=4;
    if (read_string(&r,&type,&type_size) || read_string(&r,&json,&json_size) || read_string(&r,&from,&from_size) ||
        read_string(&r,&to,&to_size) || r.end-r.p<4) return;
    if (service_size!=17 || memcmp(service,"sessionInvitation",17)) return;
    Invite invite={0};
    copy_text(invite.from,sizeof(invite.from),from,from_size);
    memcpy(&pairs,r.p,4); r.p+=4;
    for (uint32_t i=0;i<pairs && i<16;++i) {
        if (read_string(&r,&key,&key_size) || read_string(&r,&value,&value_size)) return;
        if (key_size==9 && !memcmp(key,"sessionId",9)) copy_text(invite.session,sizeof(invite.session),value,value_size);
        if (key_size==12 && !memcmp(key,"invitationId",12)) copy_text(invite.id,sizeof(invite.id),value,value_size);
    }
    if (r.end-r.p>=8) memcpy(&invite.from_account,r.p,8);
    if (!invite.id[0] || !invite.session[0] || !valid_name(invite.from,strlen(invite.from))) return;
    for (const char *c=invite.id;*c;++c) if (!isalnum((unsigned char)*c)) return;
    for (const char *c=invite.session;*c;++c) if (!isalnum((unsigned char)*c) && *c!='-') return;
    pthread_mutex_lock(&inv.lock);
    int known=inv.ask!=ASK_NONE && !strcmp(inv.asked.id,invite.id);
    for (int i=0;!known && i<inv.waiting_count;++i) known=!strcmp(inv.waiting[i].from,invite.from);
    if (known) { /* a new invitation from the same player replaces the old one */
        for (int i=0;i<inv.waiting_count;++i) if (!strcmp(inv.waiting[i].from,invite.from)) inv.waiting[i]=invite;
    } else if (inv.waiting_count<MAX_INVITES) inv.waiting[inv.waiting_count++]=invite;
    pthread_mutex_unlock(&inv.lock);
    printf("Online: invitation from %s\n",invite.from); fflush(stdout);
}
static void *answer_invitation(void *arg) {
    const int join=arg!=NULL;
    char path[128], text[192];
    pthread_mutex_lock(&inv.lock);
    const Invite invite=inv.asked;
    pthread_mutex_unlock(&inv.lock);
    snprintf(path,sizeof(path),"/v1/users/me/invitations/%s",invite.id);
    Reply reply={0};
    const int status=web_call(join ? "PUT" : "DELETE",path,join ? "{\"usedFlag\":true}" : NULL,&reply);
    free_reply(&reply);
    const int ok=status==204 || status==200;
    pthread_mutex_lock(&inv.lock);
    if (join && ok && inv.event_count<MAX_INVITES) {
        /* OrbisNpSessionInvitationEventParam: session id @0, invitation id @48, flag @112 (1: from an
         * invitation), our online id @120, user @140, the inviter's online id @144, account @168. */
        uint8_t *e=inv.events[inv.event_count++];
        const int32_t flag=1, user=USER_ID;
        memset(e,0,176);
        memcpy(e,invite.session,strlen(invite.session)); memcpy(e+48,invite.id,strlen(invite.id));
        memcpy(e+112,&flag,4); memcpy(e+120,player_name,strlen(player_name)); memcpy(e+140,&user,4);
        memcpy(e+144,invite.from,strlen(invite.from)); memcpy(e+168,&invite.from_account,8);
    }
    inv.ask=ASK_NONE;
    pthread_mutex_unlock(&inv.lock);
    if (join) {
        if (ok) snprintf(text,sizeof(text),word(T_JOINING),invite.from);
        else snprintf(text,sizeof(text),word(T_EXPIRED),invite.from);
        sanctuarygpu_notice(text);
    }
    printf("Online: invitation from %s %s (%d)\n",invite.from,join ? "accepted" : "declined",status); fflush(stdout);
    return NULL;
}
/* Polled through the game's SystemService status: asks about a received invitation (when no
 * other list is up) and says how many accepted ones wait for the game. */
int runtime_online_events(void) {
    if (!signed_in_once) return 0;
    void *answer=NULL; int answering=0;
    pthread_mutex_lock(&inv.lock);
    if (inv.ask==ASK_SHOWN) {
        const int choice=sanctuarygpu_choice_poll();
        if (choice!=-1) { inv.ui=UI_NONE; inv.ask=ASK_ANSWERING; answering=1; answer=choice==0 ? (void *)1 : NULL; }
    } else if (inv.ask==ASK_NONE && inv.waiting_count && inv.ui==UI_NONE && sanctuarygpu_overlay_captures_input()==0) {
        inv.asked=inv.waiting[0];
        memmove(inv.waiting,inv.waiting+1,sizeof(Invite)*(size_t)--inv.waiting_count);
        char title[128];
        snprintf(title,sizeof(title),word(T_FROM),inv.asked.from);
        const char *const answers[]={word(T_JOIN),word(T_DECLINE)};
        if (sanctuarygpu_choice_begin(title,answers,NULL,2,0)) { inv.ui=UI_ASK; inv.ask=ASK_SHOWN; }
    }
    const int events=inv.event_count;
    pthread_mutex_unlock(&inv.lock);
    if (answering) {
        pthread_t thread;
        if (!pthread_create(&thread,NULL,answer_invitation,answer)) pthread_detach(thread);
        else answer_invitation(answer);
    }
    return events;
}
/* The next SESSION_INVITATION for sceSystemServiceReceiveEvent: 0, or -1 when none waits. */
int runtime_online_take_event(void *event) {
    pthread_mutex_lock(&inv.lock);
    const int have=inv.event_count>0;
    if (have) {
        const int32_t type=EVENT_SESSION_INVITATION;
        memset(event,0,4+176); memcpy(event,&type,4); memcpy((uint8_t *)event+4,inv.events[0],176);
        memmove(inv.events,inv.events+1,sizeof(inv.events[0])*(size_t)--inv.event_count);
    }
    pthread_mutex_unlock(&inv.lock);
    return have ? 0 : -1;
}

static const RuntimeExport exports[]={
    {"sceNpGetState",np_state}, {"sceNpRegisterStateCallbackForToolkit",np_register_toolkit},
    {"sceNpCheckCallback",np_check_callback}, {"sceNpCheckCallbackForLib",np_check_callback},
    {"sceNpGetAccountIdA",np_account_id}, {"sceNpGetUserIdByAccountId",np_user_by_account},
    {"sceNpGetAccountCountryA",np_country}, {"sceNpCheckNpAvailabilityA",np_available},
    {"sceNpCheckPlus",np_plus}, {"sceNpGetParentalControlInfoA",np_parental}, {"sceNpPollAsync",np_poll},
    {"sceNpAuthGetIdTokenA",np_id_token}, {"sceNpAuthPollAsync",np_auth_poll},
    {"sceNpWebApiCreateContextA",web_object}, {"sceNpWebApiCreateExtdPushEventFilter",web_object},
    {"sceNpWebApiRegisterExtdPushEventCallbackA",web_object},
    {"sceNpWebApiCreateRequest",web_create}, {"sceNpWebApiSendRequest2",web_send},
    {"sceNpWebApiReadData",web_read}, {"sceNpWebApiDeleteRequest",web_delete},
    {"sceHttpCreateRequestWithURL2",http_create}, {"sceHttpAddRequestHeader",http_header},
    {"sceHttpSendRequest",http_send}, {"sceHttpGetStatusCode",http_status},
    {"sceHttpGetResponseContentLength",http_length}, {"sceHttpReadData",http_read},
    {"sceHttpGetAllResponseHeaders",http_all_headers}, {"sceHttpParseResponseHeader",http_parse_header},
    {"sceHttpDeleteRequest",http_delete},
    {"sceNetResolverStartNtoa",resolve_name},
    {"sceInvitationDialogInitialize",invitation_init}, {"sceInvitationDialogTerminate",invitation_term},
    {"sceInvitationDialogOpenA",invitation_open}, {"sceInvitationDialogUpdateStatus",invitation_status},
    {"sceInvitationDialogGetResultA",invitation_result},
};
uintptr_t runtime_online_resolve(const char *name) {
    return signed_in_once ? RUNTIME_LOOKUP(exports,name) : 0;
}
