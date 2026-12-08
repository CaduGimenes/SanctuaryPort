/* SANCTUARY_PAD_MAP / SANCTUARY_KEY_MAP parsing (src/runtime_pad.c). */
#define _GNU_SOURCE
#include <assert.h>
#include "../src/runtime_pad.c"

int sanctuarygpu_overlay_captures_input(void) { return 0; }
int sanctuarygpu_vibration_percent(void) { return 100; }
void sanctuarygpu_request_screenshot(void) {}
void runtime_user_events(void) {}
void runtime_discord_tick(void) {}
/* Profiles (runtime_profiles.c): every seat has one unless a test says otherwise. */
static unsigned not_ready, seats_left;
int runtime_profile_seat_ready(int user) { return !(not_ready & (1u<<user)); }
void runtime_profile_seat_left(int user) { seats_left|=1u<<user; }
static int devices_seen;
void runtime_profile_device(int user, const char *serial, const char *path, const char *guid) { (void)user; (void)serial; (void)path; (void)guid; ++devices_seen; }
static int pause_keys;
void sanctuarygpu_mouse_pause_key(void) { ++pause_keys; }
static int aim_style;
int sanctuarygpu_mouse_aim_style(void) { return aim_style; }
static int aim_sensitivity=100;
int sanctuarygpu_mouse_aim_sensitivity(void) { return aim_sensitivity; }
static int wheel_speed=120;
int sanctuarygpu_wheel_turn_speed(void) { return wheel_speed; }
uintptr_t runtime_lookup(const RuntimeExport *table, size_t count, const char *name) {
    (void)table; (void)count; (void)name;
    return 0;
}

/* PS4 buttons a host source presses in `map`. */
static uint32_t pressed_by(const ButtonMap *map, int source) {
    uint32_t ps=0;
    for (size_t i=0;i<map->count;++i) if (map->entries[i].source==source) ps|=map->entries[i].ps;
    return ps;
}

int main(void) {
    ButtonMap keys=key_map;
    assert(apply_button_map(&keys,NULL,true)==0 && apply_button_map(&keys,"",true)==0);
    assert(keys.count==key_map.count);

    /* Swap: Q presses Cross, Space presses Triangle; Space no longer presses Cross. */
    assert(apply_button_map(&keys," cross = Q , triangle=Space",true)==2);
    assert(pressed_by(&keys,SDL_SCANCODE_Q)==BTN_CROSS);
    assert(pressed_by(&keys,SDL_SCANCODE_SPACE)==BTN_TRIANGLE);
    assert(pressed_by(&keys,SDL_SCANCODE_E)==BTN_SQUARE);

    /* Names with spaces, any case; the last entry for a button wins. */
    ButtonMap again=key_map;
    assert(apply_button_map(&again,"CIRCLE=left shift,circle=Left Ctrl",true)==2);
    assert(pressed_by(&again,SDL_SCANCODE_LCTRL)==BTN_CIRCLE);
    assert(pressed_by(&again,SDL_SCANCODE_LSHIFT)==0);

    /* Bad entries are skipped and leave the defaults alone. */
    ButtonMap bad=key_map;
    assert(apply_button_map(&bad,"bogus=Q,cross=NotAKey,circle,=Q,square=,,",true)==0);
    assert(bad.count==key_map.count && pressed_by(&bad,SDL_SCANCODE_SPACE)==BTN_CROSS);

    /* Gamepad: Xbox layout swap; 'touchpad' is the left click, Back stays the right click and
     * the real touchpad click keeps its fingers. */
    ButtonMap pad=pad_map;
    assert(apply_button_map(&pad,"cross=b,circle=a,touchpad=misc1",false)==3);
    assert(pressed_by(&pad,SDL_GAMEPAD_BUTTON_EAST)==BTN_CROSS);
    assert(pressed_by(&pad,SDL_GAMEPAD_BUTTON_SOUTH)==BTN_CIRCLE);
    assert(pressed_by(&pad,SDL_GAMEPAD_BUTTON_MISC1)==CLICK_LEFT);
    assert(pressed_by(&pad,SDL_GAMEPAD_BUTTON_BACK)==CLICK_RIGHT);
    assert(pressed_by(&pad,SDL_GAMEPAD_BUTTON_TOUCHPAD)==BTN_TOUCHPAD);
    assert(apply_button_map(&pad,"touchpad_right=guide,touchpad_left=paddle1",false)==2);
    assert(pressed_by(&pad,SDL_GAMEPAD_BUTTON_BACK)==0 && pressed_by(&pad,SDL_GAMEPAD_BUTTON_GUIDE)==CLICK_RIGHT);
    assert(pressed_by(&pad,SDL_GAMEPAD_BUTTON_MISC1)==0 && pressed_by(&pad,SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1)==CLICK_LEFT);
    assert(apply_button_map(&pad,"cross=Space",false)==0); /* a key name is no gamepad button */
    /* Keyboard: each side has a key of its own. */
    assert(pressed_by(&key_map,SDL_SCANCODE_TAB)==CLICK_LEFT && pressed_by(&key_map,SDL_SCANCODE_BACKSPACE)==CLICK_RIGHT);
    ButtonMap sides=key_map;
    assert(apply_button_map(&sides,"touchpad_right=Delete",true)==1);
    assert(pressed_by(&sides,SDL_SCANCODE_BACKSPACE)==0 && pressed_by(&sides,SDL_SCANCODE_DELETE)==CLICK_RIGHT);
    /* Comma and Equals stand for the two separator keys; Escape is an ordinary key. */
    ButtonMap marks=key_map;
    assert(apply_button_map(&marks,"cross=Comma,circle=equals,square=Escape",true)==3);
    assert(pressed_by(&marks,SDL_SCANCODE_COMMA)==BTN_CROSS && pressed_by(&marks,SDL_SCANCODE_EQUALS)==BTN_CIRCLE);
    assert(pressed_by(&marks,SDL_SCANCODE_ESCAPE)==BTN_SQUARE);

    /* Mouse names on the keyboard map (any case); they take the button from its default key. */
    ButtonMap mouse=key_map;
    assert(apply_button_map(&mouse,"square=Mouse Left,triangle=mouse right,circle=Mouse Middle,"
                                   "l1=Wheel Up,r1=wheel down,l2=Mouse Back,r2=Mouse Forward",true)==7);
    assert(pressed_by(&mouse,MOUSE_LEFT)==BTN_SQUARE && pressed_by(&mouse,SDL_SCANCODE_E)==0);
    assert(pressed_by(&mouse,MOUSE_RIGHT)==BTN_TRIANGLE && pressed_by(&mouse,MOUSE_MIDDLE)==BTN_CIRCLE);
    assert(pressed_by(&mouse,WHEEL_UP)==BTN_L1 && pressed_by(&mouse,WHEEL_DOWN)==BTN_R1);
    assert(pressed_by(&mouse,MOUSE_BACK)==BTN_L2 && pressed_by(&mouse,MOUSE_FORWARD)==BTN_R2);
    assert(apply_button_map(&pad_map,"cross=Mouse Left",false)==0); /* the gamepad map has no mouse */

    /* Alternatives: every name of `Space|K` presses the button; a bad one is skipped. */
    ButtonMap alts=key_map;
    assert(apply_button_map(&alts,"cross=Space|K|NotAKey,circle=Mouse Middle|0",true)==2);
    assert(pressed_by(&alts,SDL_SCANCODE_SPACE)==BTN_CROSS && pressed_by(&alts,SDL_SCANCODE_K)==(BTN_CROSS|BTN_DOWN));
    assert(pressed_by(&alts,MOUSE_MIDDLE)==BTN_CIRCLE && pressed_by(&alts,SDL_SCANCODE_0)==BTN_CIRCLE);
    assert(pressed_by(&alts,SDL_SCANCODE_LSHIFT)==0);

    /* #105: the stick directions are keyboard-map entries. By default WASD and the arrows. */
    assert(pressed_by(&key_map,SDL_SCANCODE_W)==MOVE_UP && pressed_by(&key_map,SDL_SCANCODE_RIGHT)==LOOK_RIGHT);
    PadData still={0};
    still.left_x=still.left_y=still.right_x=still.right_y=128;
    key_sticks(&still,LOOK_RIGHT|MOVE_UP);
    assert(still.right_x==255 && still.right_y==128 && still.left_y==0 && still.left_x==128);
    /* #113: evade_mod has no key by default; held, the move keys push the right stick instead. */
    for (size_t i=0;i<key_map.count;++i) assert(key_map.entries[i].ps!=EVADE_MOD);
    ButtonMap evade=key_map;
    assert(apply_button_map(&evade,"evade_mod=Left Alt",true)==1);
    assert(pressed_by(&evade,SDL_SCANCODE_LALT)==EVADE_MOD && pressed_by(&evade,SDL_SCANCODE_W)==MOVE_UP);
    PadData roll={0};
    roll.left_x=roll.left_y=roll.right_x=roll.right_y=128;
    key_sticks(&roll,EVADE_MOD|MOVE_UP|MOVE_RIGHT);
    assert(roll.left_x==128 && roll.left_y==128 && roll.right_y==0 && roll.right_x==255);
    PadData alone={0};
    alone.left_x=alone.left_y=alone.right_x=alone.right_y=128;
    key_sticks(&alone,EVADE_MOD);
    assert(alone.left_x==128 && alone.left_y==128 && alone.right_x==128 && alone.right_y==128);
    assert(apply_button_map(&evade,"evade_mod=None",true)==1 && pressed_by(&evade,SDL_SCANCODE_LALT)==0);
    ButtonMap evade_pad=pad_map;
    assert(apply_button_map(&evade_pad,"evade_mod=a",false)==0); /* keyboard only */
    /* The reporter's layout: right stick on 7 8 9 0, the d-pad on the arrows. An arrow presses the
     * d-pad only, and the right stick follows its own keys only. */
    ButtonMap report=key_map;
    assert(apply_button_map(&report,"up=Up,right=Right,down=Down,left=Left,"
                                    "look_up=7,look_down=8,look_left=9,look_right=0",true)==8);
    assert(pressed_by(&report,SDL_SCANCODE_UP)==BTN_UP && pressed_by(&report,SDL_SCANCODE_RIGHT)==BTN_RIGHT);
    assert(pressed_by(&report,SDL_SCANCODE_DOWN)==BTN_DOWN && pressed_by(&report,SDL_SCANCODE_LEFT)==BTN_LEFT);
    assert(pressed_by(&report,SDL_SCANCODE_7)==LOOK_UP && pressed_by(&report,SDL_SCANCODE_8)==LOOK_DOWN);
    assert(pressed_by(&report,SDL_SCANCODE_9)==LOOK_LEFT && pressed_by(&report,SDL_SCANCODE_0)==LOOK_RIGHT);
    assert(pressed_by(&report,SDL_SCANCODE_I)==0);
    /* A direction on None follows no key; mouse names work; the gamepad map has no stick names. */
    ButtonMap sticks=key_map;
    assert(apply_button_map(&sticks,"move_up=None,move_left=Mouse Back|Keypad 4",true)==2);
    assert(pressed_by(&sticks,SDL_SCANCODE_W)==0 && pressed_by(&sticks,SDL_SCANCODE_A)==0);
    assert(pressed_by(&sticks,MOUSE_BACK)==MOVE_LEFT && pressed_by(&sticks,SDL_SCANCODE_KP_4)==MOVE_LEFT);
    ButtonMap no_sticks=pad_map;
    assert(apply_button_map(&no_sticks,"look_up=dpup,move_up=None",false)==0 && no_sticks.count==pad_map.count);

    /* Sources: mouse masks, wheel pulses, and keys only inside the scancode range. */
    bool held[SDL_SCANCODE_COUNT]={0};
    held[SDL_SCANCODE_E]=true;
    const bool no_wheel[2]={false,false}, up[2]={true,false};
    assert(source_down(SDL_SCANCODE_E,held,0,no_wheel) && !source_down(SDL_SCANCODE_Q,held,0,no_wheel));
    assert(source_down(MOUSE_LEFT,held,SDL_BUTTON_LMASK,no_wheel));
    assert(!source_down(MOUSE_RIGHT,held,SDL_BUTTON_LMASK,no_wheel));
    assert(source_down(MOUSE_BACK,held,SDL_BUTTON_X1MASK,no_wheel));
    assert(source_down(MOUSE_FORWARD,held,SDL_BUTTON_X2MASK,no_wheel));
    assert(source_down(WHEEL_UP,held,0,up) && !source_down(WHEEL_DOWN,held,0,up));

    /* Two notches up: press, gap, press, then idle; the other direction stays up. */
    SDL_SetAtomicInt(&wheel_ticks[0],2);
    const uint64_t t0=1000;
    assert(wheel_held(0,t0) && wheel_held(0,t0+WHEEL_PRESS_US-1));
    assert(!wheel_held(0,t0+WHEEL_PRESS_US));
    const uint64_t t1=t0+WHEEL_PRESS_US+WHEEL_GAP_US;
    assert(wheel_held(0,t1) && !wheel_held(0,t1+WHEEL_PRESS_US));
    assert(!wheel_held(0,t1+WHEEL_PRESS_US+WHEEL_GAP_US));
    assert(!wheel_held(1,t1));
    /* Notches beyond the limit are dropped, and the menu drops the rest. */
    SDL_Event spin={0};
    spin.type=SDL_EVENT_MOUSE_WHEEL; spin.wheel.integer_y=-10;
    mouse_watch(NULL,&spin);
    assert(SDL_GetAtomicInt(&wheel_ticks[1])==WHEEL_MAX_PENDING);
    drop_wheel();
    assert(SDL_GetAtomicInt(&wheel_ticks[1])==0 && !wheel_held(1,t1));

    /* The pause key tells the window once per press; L1 + touchpad right (photo mode) does not,
     * and neither does a gamepad's Select (the same button, not from the keyboard: #36). */
    PadData menu={0};
    menu.buttons=CLICK_RIGHT; note_pause_key(&menu,CLICK_RIGHT); note_pause_key(&menu,CLICK_RIGHT);
    assert(pause_keys==1);
    menu.buttons=0; note_pause_key(&menu,0);
    menu.buttons=CLICK_RIGHT|BTN_L1; note_pause_key(&menu,CLICK_RIGHT);
    assert(pause_keys==1);
    menu.buttons=0; note_pause_key(&menu,0);
    menu.buttons=CLICK_RIGHT; note_pause_key(&menu,CLICK_RIGHT);
    assert(pause_keys==2);
    menu.buttons=0; note_pause_key(&menu,0);
    menu.buttons=CLICK_RIGHT; note_pause_key(&menu,0);
    assert(pause_keys==2);

    /* L2 aim: the right stick follows the mouse's movement while L2 is held, then lets go. */
    SDL_Event glide={0};
    glide.type=SDL_EVENT_MOUSE_MOTION;
    PadData item={0};
    item.right_x=item.right_y=128; item.timestamp=50000000;
    glide.motion.xrel=500.0f; mouse_watch(NULL,&glide);
    apply_mouse_aim(&item);                                   /* no L2: untouched, motion dropped */
    assert(item.right_x==128 && item.right_y==128);
    item.buttons=BTN_L2; item.timestamp+=16000;
    glide.motion.xrel=10.0f; glide.motion.yrel=-5.0f; mouse_watch(NULL,&glide);
    apply_mouse_aim(&item);                                   /* right and up, partly tilted */
    assert(item.right_x>128 && item.right_x<255 && item.right_y<128 && item.right_y>0);
    const uint8_t tilt=item.right_x;
    item.right_x=item.right_y=128; item.timestamp+=16000;     /* a gap between mouse reports */
    apply_mouse_aim(&item);
    assert(item.right_x==tilt);
    item.right_x=item.right_y=128; item.timestamp+=AIM_HOLD_US; /* stopped: the stick is let go */
    apply_mouse_aim(&item);
    assert(item.right_x==128 && item.right_y==128);
    glide.motion.xrel=-400.0f; glide.motion.yrel=0; mouse_watch(NULL,&glide);
    item.timestamp+=16000;
    apply_mouse_aim(&item);                                   /* fast to the left: full tilt */
    assert(item.right_x==0 && item.right_y==128);

    /* Absolute: the offset from where the mouse was at the L2 press, kept while the mouse rests. */
    aim_style=1;
    item.buttons=0; item.timestamp+=16000;
    apply_mouse_aim(&item);                                   /* L2 released: forget the centre */
    item.buttons=BTN_L2; item.right_x=item.right_y=128;
    glide.motion.xrel=100.0f; glide.motion.yrel=0; mouse_watch(NULL,&glide);
    item.timestamp+=16000;
    apply_mouse_aim(&item);                                   /* half way to full tilt */
    assert(item.right_x==128+63 && item.right_y==128);
    item.right_x=item.right_y=128; item.timestamp+=AIM_HOLD_US*4;
    apply_mouse_aim(&item);                                   /* resting: still pointing there */
    assert(item.right_x==128+63);
    glide.motion.xrel=1000.0f; mouse_watch(NULL,&glide);
    apply_mouse_aim(&item);                                   /* far past the edge: full tilt */
    assert(item.right_x==255);
    item.right_x=128;
    glide.motion.xrel=-200.0f; mouse_watch(NULL,&glide);
    apply_mouse_aim(&item);                                   /* back by the radius: centred, let go */
    assert(item.right_x==128 && item.right_y==128);
    aim_sensitivity=50;                                       /* half: twice the mouse for the same stick */
    glide.motion.xrel=100.0f; mouse_watch(NULL,&glide);
    apply_mouse_aim(&item);
    assert(item.right_x==128+31);
    aim_sensitivity=100;
    aim_style=0;

    /* #112: the wheel-turn keys. By default the mouse wheel (down clockwise, up counter-clockwise);
     * they can be remapped like the stick directions, and the gamepad map has none. */
    assert(pressed_by(&key_map,WHEEL_DOWN)==WHEEL_CW && pressed_by(&key_map,WHEEL_UP)==WHEEL_CCW);
    ButtonMap turns=key_map;
    assert(apply_button_map(&turns,"wheel_cw=T|Keypad 6,wheel_ccw=None",true)==2);
    assert(pressed_by(&turns,SDL_SCANCODE_T)==WHEEL_CW && pressed_by(&turns,SDL_SCANCODE_KP_6)==WHEEL_CW);
    assert(pressed_by(&turns,WHEEL_DOWN)==0 && pressed_by(&turns,WHEEL_UP)==0);
    /* A wheel given to a button stops turning the stick (the mouse test above: l1/r1 on the wheel),
     * unless the map keeps it on a turn key too, before or after. */
    assert(pressed_by(&mouse,WHEEL_UP)==BTN_L1 && pressed_by(&mouse,WHEEL_DOWN)==BTN_R1);
    ButtonMap shared=key_map;
    assert(apply_button_map(&shared,"wheel_cw=Wheel Down,l1=Wheel Down,r1=Wheel Up,wheel_ccw=Wheel Up",true)==4);
    assert(pressed_by(&shared,WHEEL_DOWN)==(BTN_L1|WHEEL_CW) && pressed_by(&shared,WHEEL_UP)==(BTN_R1|WHEEL_CCW));
    ButtonMap no_turns=pad_map;
    assert(apply_button_map(&no_turns,"wheel_cw=dpright",false)==0);
    assert((WHEEL_KEYS & STICK_KEYS)==WHEEL_KEYS); /* never shown to the game as buttons */

    /* Turning: a press steps WHEEL_STEP_DEG from where the stick last pointed; held, it keeps
     * turning at the menu's speed; released, the stick is the keys' or the gamepad's again. */
    PadData wheel={0};
    wheel.timestamp=100000000;
    wheel.left_x=255; wheel.left_y=128;
    turn_wheel(&wheel,0);                                     /* D held: the stick points right (90) */
    assert(fabs(wheel_turn.angle-90)<1);
    wheel.left_x=wheel.left_y=128; wheel.timestamp+=16000;
    turn_wheel(&wheel,0);                                     /* back at rest: still 90 */
    assert(fabs(wheel_turn.angle-90)<1 && wheel.left_x==128);
    wheel.timestamp+=16000;
    turn_wheel(&wheel,WHEEL_CW);                              /* one press: 105, full tilt */
    assert(fabs(wheel_turn.angle-105)<1e-9);
    const double tilt_x=wheel.left_x-128, tilt_y=wheel.left_y-128;
    assert(fabs(sqrt(tilt_x*tilt_x+tilt_y*tilt_y)-127)<2);
    assert(fabs(atan2(tilt_x,-tilt_y)*180/WHEEL_PI-105)<1);
    wheel.left_x=wheel.left_y=128; wheel.timestamp+=WHEEL_REPEAT_US-1;
    turn_wheel(&wheel,WHEEL_CW);                              /* held, before the repeat: no turn */
    assert(fabs(wheel_turn.angle-105)<1e-9);
    wheel.timestamp+=WHEEL_MAX_STEP_US/2;                     /* held: speed * time */
    turn_wheel(&wheel,WHEEL_CW);
    assert(fabs(wheel_turn.angle-(105+120.0*WHEEL_MAX_STEP_US/2/1e6))<1e-6);
    const double held_at=wheel_turn.angle;
    wheel.timestamp+=2000000;                                 /* a stall: at most WHEEL_MAX_STEP_US */
    turn_wheel(&wheel,WHEEL_CW);
    assert(fabs(wheel_turn.angle-(held_at+120.0*WHEEL_MAX_STEP_US/1e6))<1e-6);
    wheel.timestamp+=16000;
    turn_wheel(&wheel,WHEEL_CW|WHEEL_CCW);                    /* both: held still */
    const double both_at=wheel_turn.angle;
    wheel.timestamp+=WHEEL_REPEAT_US*2;
    turn_wheel(&wheel,WHEEL_CW|WHEEL_CCW);
    assert(fabs(wheel_turn.angle-both_at)<1e-9);
    wheel.timestamp+=16000;
    turn_wheel(&wheel,0);
    wheel.left_x=wheel.left_y=128;
    /* Counter-clockwise across the top wraps to 359..0; up (W) restarts at 0. */
    wheel.left_x=128; wheel.left_y=0; wheel.timestamp+=16000;
    turn_wheel(&wheel,0);
    assert(fabs(wheel_turn.angle)<1);
    wheel.timestamp+=16000;
    turn_wheel(&wheel,WHEEL_CCW);
    assert(fabs(wheel_turn.angle-345)<1 && wheel.left_x<128 && wheel.left_y<128);
    wheel.timestamp+=16000;
    turn_wheel(&wheel,0);
    /* Every slot of both wheels is reached by presses (14 slots of the equipment wheel, 11 of the
     * skill wheel, each a sector around the circle), and by holding at the fastest speed with
     * slow reads. */
    for (int pass=0;pass<2;++pass) {
        const int slots[2]={14,11};
        for (int w=0;w<2;++w) {
            bool hit[14]={0};
            wheel_turn.angle=0; wheel_turn.held=0;
            wheel_speed=pass ? 360 : 120;
            for (int n=0;n<400;++n) {
                wheel.left_x=wheel.left_y=128;
                wheel.timestamp+=pass ? 70000 : 16000;        /* pass 1: reads at 14 Hz, held */
                turn_wheel(&wheel,WHEEL_CW);
                if (!pass) { wheel.timestamp+=16000; turn_wheel(&wheel,0); } /* pass 0: taps */
                const double angle=fmod(atan2(wheel.left_x-128.0,-(wheel.left_y-128.0))*180/WHEEL_PI+360,360);
                hit[(int)(angle/(360.0/slots[w]))%slots[w]]=true;
            }
            for (int slot=0;slot<slots[w];++slot) assert(hit[slot]);
        }
    }
    wheel_speed=120;

    puts("PASS: pad and key maps");
}
