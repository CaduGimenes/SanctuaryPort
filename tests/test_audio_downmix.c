/* 7.1 to stereo fold (src/runtime_audio.c). */
#define _GNU_SOURCE
#include <assert.h>
#include <math.h>
#include "../src/runtime_audio.c"

uintptr_t runtime_lookup(const RuntimeExport *table, size_t count, const char *name) {
    (void)table; (void)count; (void)name;
    return 0;
}

static int near(float a, float b) { return fabsf(a-b)<1e-3f; }

/* One float frame in SDL order (FL FR C LFE BL BR SL SR) folded to stereo. */
static void fold_width(const float in[8], float out[2], float width) {
    unsigned char buf[8*4];
    memcpy(buf,in,sizeof(buf));
    assert(downmix_stereo(buf,1,1,width)==2*4);
    memcpy(out,buf,2*4);
}
static void fold_one(const float in[8], float out[2]) { fold_width(in,out,1.0f); }

int main(void) {
    float lr[2];
    /* Front channels pass at full level (SDL kept only ~0.21 of them). */
    fold_one((const float[8]){0.5f,0,0,0,0,0,0,0},lr); assert(near(lr[0],0.5f) && near(lr[1],0));
    fold_one((const float[8]){0,0.5f,0,0,0,0,0,0},lr); assert(near(lr[0],0) && near(lr[1],0.5f));
    /* Center and surrounds at -3 dB; LFE dropped. */
    fold_one((const float[8]){0,0,0.5f,0,0,0,0,0},lr); assert(near(lr[0],0.35355f) && near(lr[1],0.35355f));
    fold_one((const float[8]){0,0,0,1,0,0,0,0},lr); assert(near(lr[0],0) && near(lr[1],0));
    fold_one((const float[8]){0,0,0,0,0.5f,0,0.5f,0},lr); assert(near(lr[0],0.70711f) && near(lr[1],0));
    /* A loud mix is clamped instead of going past full scale. */
    fold_one((const float[8]){1,-1,1,0,1,-1,1,-1},lr); assert(lr[0]==1.0f && lr[1]==-1.0f);

    /* s16 frames, several in one buffer folded in place. */
    int16_t s[2*8]={16384,0,0,0,0,0,0,0, 32767,32767,32767,0,32767,32767,32767,32767};
    assert(downmix_stereo((unsigned char *)s,2,0,1.0f)==2*2*2);
    assert(s[0]==16383 && s[1]==0);
    assert(s[2]==32767 && s[3]==32767);
    /* SANCTUARY_STEREO_WIDTH (#137): a hard-left sound keeps its level but reaches the right
       ear too; centered sounds are unchanged; 0 is mono. */
    fold_width((const float[8]){0.5f,0,0,0,0,0,0,0},lr,0.6f); assert(near(lr[0],0.4f) && near(lr[1],0.1f));
    fold_width((const float[8]){0,0,0.5f,0,0,0,0,0},lr,0.6f); assert(near(lr[0],0.35355f) && near(lr[1],0.35355f));
    fold_width((const float[8]){0,0,0,0,0,0.5f,0,0},lr,0.0f); assert(near(lr[0],lr[1]) && near(lr[0],0.17678f));
    assert(stereo_width(NULL)==1.0f && stereo_width("")==1.0f && stereo_width("abc")==1.0f);
    assert(stereo_width("150")==1.0f && stereo_width("-1")==1.0f && stereo_width("60x")==1.0f);
    assert(near(stereo_width("60"),0.6f) && stereo_width("0")==0.0f);
    puts("audio downmix ok");
    return 0;
}
