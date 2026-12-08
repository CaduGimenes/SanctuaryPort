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
 * Not done: invitations and push events (a friend's new game shows after the next sign-in).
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
enum { CMD_LOGIN=0, CMD_KEEPALIVE=13, CMD_GET_TOKEN=39 };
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
/* Keeps the session: a request now and then, and a new sign-in after a lost connection. The
 * server's notifications (invitations) are read and dropped. */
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
            uint8_t kind, body[256]; uint16_t command; size_t size;
            lost=read_packet(s,&kind,&command,body,sizeof(body),&size)!=0;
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
};
uintptr_t runtime_online_resolve(const char *name) {
    return signed_in_once ? RUNTIME_LOOKUP(exports,name) : 0;
}
