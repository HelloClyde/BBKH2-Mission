#include "port.h"
#include "h2_abi.h"
#include "compat/data_layout.h"

enum { DOWN=0x10, UP=0x12, TIMER=0x144, ESC=1, OK=28, LEFT=105, RIGHT=106,
       PORTRAIT=1000, CORNER, MAP, DIALOG, HUD, OVERVIEW };
typedef struct { U type,code,point; } Event;
static Event queue[32];
static U take,put,next_tick;
static int owner, pressed, last_x,last_y,start_world, skip, previous_keys;
static U held_since, last_move;
static int last_mx,last_my;
int mission_world, mission_plain;

/* The standalone loop doesn't dispatch GUI messages, so the GUI software
   tick can stay unchanged indefinitely. Use the SDK's independent TCU5. */
typedef void (*DelayUs)(unsigned);
static DelayUs delay_us;
static int clock_active;
static U elapsed_ms, stagnant_polls;

void game_time_start(void)
{
    clock_active=h2_frame_clock_start()==0;
    delay_us=(DelayUs)h2_service_entry(H2_SERVICE_KERNEL,0x50);
    elapsed_ms=stagnant_polls=0;
}

U now_ms(void)
{
    if(clock_active) {
        uint64_t ticks;
        if(!h2_frame_clock_read(&ticks)) {
            U ms=(U)(ticks*1000u/H2_FRAME_CLOCK_HZ);
            if(ms!=elapsed_ms) stagnant_polls=0;
            elapsed_ms=ms;
        } else {
            h2_frame_clock_stop();
            clock_active=0;
        }
    }
    return elapsed_ms;
}

/* A busy TCU5, or a counter that has stopped, must not stall a timer or
   a long press. Only idle polls advance the fallback, never audio calls. */
static void idle_clock(void)
{
    if(clock_active) {
        now_ms();
        if(clock_active && ++stagnant_polls<4096) return;
        h2_frame_clock_stop();
        clock_active=0;
    }
    if(delay_us) delay_us(1000);
    elapsed_ms++;
}

#ifdef MISSION_H2_DEBUG
void mission_debug_idle(void)
{
    idle_clock();
}
#endif

U event_post(U type,U code,U position)
{
    if (put-take==32) return 0;
    queue[put++%32]=(Event){type,code,position};
    return 1;
}
void input_clear(void) { take=put=0; }

static void tap_key(U code)
{
    event_post(DOWN,code,0);
    event_post(UP,code,0);
}

static int inside(int x,int y,int l,int t,int w,int h)
{
    return x>=l && x<l+w && y>=t && y<t+h;
}

void button(Pixel *p,int x,int y,int w,int h,const char *s,int style,int down)
{
    static const Pixel tops[]={0x32ca,0x1470,0xa2c5,0x526e,0x5944};
    static const Pixel fills[]={0x19a7,0x09aa,0x7902,0x2949,0x38c3};
    Pixel rim=down?0xffff:style==1?0x969f:style==3?0xadfa:0xee0b;
    fill(p,x+2,y,w-4,h,0x0021);
    fill(p,x,y+2,w,h-4,0x0021);
    fill(p,x+2,y+1,w-4,h-2,rim);
    fill(p,x+1,y+2,w-2,h-4,rim);
    fill(p,x+2,y+2,w-4,h-4,down?0xcce9:fills[style]);
    fill(p,x+2,y+2,w-4,h/2-2,down?0xff73:tops[style]);
    int size=(h>=25 && (int)strlen(s)*8<=w-4)?16:12;
    int tx=x+(w-(int)strlen(s)*size/2)/2,ty=y+(h-size)/2+down;
    if(!down) text(p,tx+1,ty+1,size,0x0000,-1,s);
    text(p,tx,ty,size,down?0x1062:0xffbb,-1,s);
}

static void panel(Pixel *p,int x,int y,int w,int h)
{
    fill(p,x-1,y-1,w+2,h+2,0x0000);
    fill(p,x,y,w,h,0xed89);
    fill(p,x+1,y+1,w-2,h-2,0x20c3);
    fill(p,x+3,y+3,w-6,h-6,0x10e5);
    fill(p,x+6,y+6,w-12,28,0x21a8);
}

/* Keep the game's original HUD. In the field, the otherwise unused
   portrait offers the two combat actions without covering the map. */
static int control(int x,int y)
{
    if(!mission_world) return !mission_plain && x>=436 && y<34?CORNER:DIALOG;
    if(minimap_hit(x,y)) return OVERVIEW;
    if(inside(x,y,0,0,48,54)) return PORTRAIT;
    if(y>=254 || (x<48 && y>=65 && y<=188) || (x>=398 && y>=154)) return HUD;
    return MAP;
}

static int hardware(void)
{
    H2Keys keys;
    if(mission_poll_keys(&keys)) return previous_keys;
    return (!!keys.down[H2_KEY_ESCAPE]) | ((!!keys.down[H2_KEY_ENTER])<<1)
         | ((!!keys.down[H2_KEY_LEFT])<<2) | ((!!keys.down[H2_KEY_RIGHT])<<3);
}

void input_init(void)
{
    H2Pointer pt;
    skip=mission_poll_pointer(&pt) || (pt.buttons&H2_POINTER_PRESSED);
    previous_keys=hardware();
    next_tick=now_ms()+30;
}

/* Modal controls render on the LCD only. The current game surface is kept
   intact and the stroke that opened a dialog cannot select a second action. */
static int modal_tap(int *x,int *y)
{
    H2Pointer pt;
    int touched=0, wait=skip || pressed;
    pressed=skip=owner=0;
    while(1) {
        idle_clock();
        sound_pump();
#ifdef MISSION_H2_DEBUG
        h2db_app_poll(now_ms());
#endif
        int bits=hardware(),fresh=bits&~previous_keys;
        previous_keys=bits;
        if (fresh&1) return 0;
        if (fresh&2) return 2;
        if(mission_poll_pointer(&pt)) continue;
        if(pt.buttons&H2_POINTER_PRESSED) {
            if(!wait) {*x=pt.x;*y=pt.y;touched=1;}
        } else if(touched) return 1;
        else wait=0;
    }
}

static void resume_input(void)
{
    input_init();
    dirty=1;
}

static Pixel *modal_base(void)
{
    Pixel *p=h2_framebuffer();
    copy_pixels(p,surfaces[0].p,PIXELS);
    for(int i=0;i<PIXELS;i++) p[i]=(p[i]>>1)&0x7bef;
    return p;
}

int prompt(const char *s,const char *title,U kind)
{
    Pixel *p=modal_base();
    panel(p,40,37,400,197);
    text(p,58,49,16,0xff53,-1,title?title:"使命");
    for(int j=0;s && *s && j<5;j++) {
        char line[45]={0};int n=0;
        while(*s && *s!='\n' && *s!='\r') {
            int width=*(const uint8_t *)s>=128 && s[1]?2:1;
            if(n+width>44) break;
            while(width--) line[n++]=*s++;
        }
        while(*s=='\n'||*s=='\r') s++;
        text(p,60,81+j*19,16,0xffff,-1,line);
    }
    int left=kind?110:184;
    button(p,left,183,112,37,"确定",0,0);
    if(kind) button(p,259,183,112,37,"取消",3,0);
    h2_present_full();
    int x=0,y=0,yes=0;
    for(;;) {
        int r=modal_tap(&x,&y);
        if(!r || (r==1 && kind && inside(x,y,259,183,112,37))) break;
        if(r==2 || inside(x,y,left,183,112,37)) {yes=1;break;}
    }
    resume_input();
    return kind==4?(yes?6:7):(yes || !kind?1:2);
}

/* Grid for the player name, story input and remapping the legacy shortcuts. */
static const char letters[]="QWERTYUIOPASDFGHJKLZXCVBNM0123456789";
static const uint8_t codes[]={16,17,18,19,20,21,22,23,24,25,30,31,32,33,34,35,36,37,38,
                              44,45,46,47,48,49,50,11,2,3,4,5,6,7,8,9,10};
static const char *const hanzi[]={
    "林","李","陈","张","周","楚","王","叶","萧","云","星","辰","风","月","雪","雨","晴","夜",
    "龙","天","玄","武","剑","羽","灵","影","锋","小","明","光","梦","心","飞","兰","海","蓝"
};

int mission_keyboard(char *out,int bytes,const char *title)
{
    char value[32]={0};
    int limit=small(bytes,30),n=0,page=0,x=0,y=0,result=0;
    if(out) {
        while(n<limit && out[n]) {
            int len=(uint8_t)out[n]>=128?2:1;
            if(n+len>limit || (len==2 && !out[n+1])) break;
            memcpy(value+n,out+n,len); n+=len;
        }
    }
    for(;;) {
        Pixel *p=modal_base();
        panel(p,16,6,448,260);
        text(p,32,18,16,0xff9a,-1,title);
        if(out) text(p,207,18,16,0xffff,-1,value);
        for(int i=0;i<36;i++) {
            char s[2]={letters[i],0};
            if(page==1 && s[0]>='A') s[0]+='a'-'A';
            button(p,25+i%9*48,47+i/9*41,46,39,page==2?hanzi[i]:s,3,0);
        }
        if(out) {
            button(p,25,216,80,38,page==0?"小写":page==1?"汉字":"大写",1,0);
            button(p,110,216,78,38,"退格",3,0);
            button(p,193,216,78,38,"清空",4,0);
            button(p,276,216,90,38,"取消",3,0);
            button(p,371,216,84,38,"确定",0,0);
        } else button(p,165,216,150,38,"返回",0,0);
        h2_present_full();
        int r=modal_tap(&x,&y);
        if(!r) break;
        if(r==2 || (out && inside(x,y,371,216,84,38))) {
            if(out) {memset(out,0,limit+1);memcpy(out,value,n);result=1;}
            break;
        }
        if(inside(x,y,25,47,432,164)) {
            int i=(y-47)/41*9+(x-25)/48;
            if(!out) {result=codes[i];break;}
            if(page==2 && n+2<=limit) {
                value[n++]=hanzi[i][0]; value[n++]=hanzi[i][1];
            } else if(page!=2 && n<limit) {
                char ch=letters[i];
                value[n++]=page && ch>='A'?ch+32:ch;
            }
        } else if(y>=216) {
            if(!out || inside(x,y,276,216,90,38)) break;
            if(x<108) page=(page+1)%3;
            else if(x<191 && n) {
                int k=0,prev=0;
                while(k<n) {prev=k;k+=(uint8_t)value[k]>=128?2:1;}
                n=prev;
            } else if(x>=191 && x<274) n=0;
        }
        value[n]=0;
    }
    resume_input();
    return result;
}

/* Only for legacy dialog keys, called explicitly by holding the corner. */
static void dialog_keys(void)
{
    static const char *const names[]={"上","下","左","右","确定","返回","上页","下页",
        "空格","退格","字母键","关闭"};
    static const int keys[]={103,108,105,106,28,1,104,109,57,111,-100,0};
    Pixel *p=modal_base();
    panel(p,20,46,440,176);
    text(p,36,58,16,0xff9a,-1,"触屏按键");
    for(int i=0;i<12;i++)
        button(p,28+i%4*107,85+i/4*41,103,38,names[i],0,0);
    h2_present_full();
    int x=0,y=0;
    int r=modal_tap(&x,&y);
    resume_input();
    if(r==1 && inside(x,y,28,85,428,123)) {
        int code=keys[(y-85)/41*4+(x-28)/107];
        if(code==-100) code=mission_keyboard(NULL,0,"选择按键");
        if(code) tap_key(code);
    }
}

static int original_touch(int target)
{
    return target==MAP || target==HUD || target==DIALOG;
}

static void touch_sample(U now)
{
    H2Pointer pt;
    if(mission_poll_pointer(&pt)) return;
    if(pt.buttons&H2_POINTER_PRESSED) {
        if(skip || (pressed && !owner)) return;
        /* The hitbox changes as soon as the minimap toggles. Keep owning
           this stroke until pen-up, even if the pen is now over the world. */
        if(pressed && owner==OVERVIEW) return;
        last_x=pt.x;last_y=pt.y;
        int hit=control(last_x,last_y);
        U pos=((U)last_y<<16)|last_x;
        if(!pressed) {
            pressed=1;owner=hit;start_world=mission_world;
            held_since=last_move=now;
            last_mx=last_x;last_my=last_y;
            if(hit==OVERVIEW) minimap_toggle();
            else if(original_touch(hit)) event_post(1,0,pos);
        } else if(hit!=owner || mission_world!=start_world) {
            if(original_touch(owner) && mission_world==start_world) event_post(2,0,0xffffffffu);
            owner=0;
        } else if(owner==MAP && now-last_move>=120 &&
                  (abs(last_x-last_mx)+abs(last_y-last_my)>8 || now-held_since>360)) {
            event_post(1,0,pos);
            last_mx=last_x;last_my=last_y;last_move=now;
        } else if(owner==PORTRAIT && now-held_since>=380) {
            tap_key(g_core_session_state_2);
            owner=0;
        } else if(owner==CORNER && now-held_since>=650) {
            dialog_keys();
        }
        return;
    }
    skip=0;
    if(!pressed) return;
    int hit=owner;
    pressed=owner=0;
    if(mission_world!=start_world) return;
    U pos=((U)last_y<<16)|last_x;
    if(hit==PORTRAIT) tap_key(g_core_session_state_remaining);
    if(hit==CORNER) event_post(1,0,pos);
    if(original_touch(hit) || hit==CORNER) event_post(2,0,pos);
}

/* Low two bits select the physical attack key, next two select magic.
   The tag distinguishes this from the old config's final separator. */
uint8_t combat_keys=DEFAULT_KEYS;

void combat_keys_load(uint8_t value)
{
    combat_keys=(value&0xf0)==0xa0 && (value&3)!=((value>>2)&3)?value:DEFAULT_KEYS;
}

static void keys_sample(U now)
{
    static int sent[4];
    static U repeat[4];
    int bits=hardware();
    int map[]={ESC,OK,LEFT,RIGHT};
    int attack=combat_keys&3, magic=(combat_keys>>2)&3;
    if(mission_world) {
        map[2]=map[3]=OK;
        map[attack]=g_core_session_state_remaining;
        map[magic]=g_core_session_state_2;
    }
    for(int i=0;i<4;i++) {
        int mask=1<<i;
        if((bits&mask) && !(previous_keys&mask)) {
            sent[i]=map[i];
            event_post(DOWN,sent[i],0);
            repeat[i]=now+370;
        } else if(!(bits&mask) && (previous_keys&mask) && sent[i]) {
            event_post(UP,sent[i],0);
            sent[i]=0;
        } else if((bits&mask) && sent[i]==map[i] && (int)(now-repeat[i])>=0 &&
                  (mission_world ? (i==attack || i==magic) : i>1)) {
            event_post(DOWN,sent[i],0);repeat[i]=now+180;
        }
    }
    previous_keys=bits;
}

U event_poll(U *event)
{
    /* All game and dialog loops call the same blocking event pump. An
       unserviced GUI queue cannot stall the pen or generate an extra ESC. */
    for(;;) {
        sound_pump();
        screen_present();
#ifdef MISSION_H2_DEBUG
        h2db_app_poll(now_ms());
#endif
        if(take!=put) {
            Event e=queue[take++%32];
            event[0]=e.type;event[1]=e.code;event[2]=e.point;
            return 1;
        }
        U now=now_ms();
        touch_sample(now);
        keys_sample(now);
        if(take!=put) continue;
        if((int)(now-next_tick)>=0) {
            next_tick+=30;
            if((int)(now-next_tick)>30) next_tick=now+30;
            event[0]=TIMER;event[1]=1;event[2]=0;
            return 1;
        }
        idle_clock();
    }
}
