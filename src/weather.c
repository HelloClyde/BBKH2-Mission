#include "port.h"

/* Draw on the composed world before the status panel and minimap. All
   coordinates are native pixels. No textures, floating point, or game RNG. */
enum { CLEAR, RAIN, MIST, LEAVES, SNOW, SAND, VOLCANIC };

static __attribute__((noinline)) int weather_for_map(U id)
{
    switch(id) {
    case 718: case 723: case 742: return RAIN;
    case 408: return MIST;
    case 710: case 714: return LEAVES;
    case 732: case 746: case 754: case 758: case 764: case 768: case 838: return SNOW;
    case 774: case 782: case 788: case 792: case 796: case 798: case 800: return SAND;
    case 804: case 808: case 813: case 817: case 821:
    case 825: case 831: case 833: case 835: return VOLCANIC;
    default: return CLEAR;
    }
}

static U seed_for(U n)
{
    n^=n>>16; n*=0x7feb352d; n^=n>>15; n*=0x846ca68b;
    return n^(n>>16);
}

/* Parabolic approximation to a sine, 256 steps and an amplitude of 64. */
static int wave(U phase)
{
    int x=(int)(phase&127)-64;
    int y=64-(x*x>>6);
    return phase&128?-y:y;
}

static int wrap(int n,int period)
{
    int r=n%period;
    return r<0?r+period:r;
}

/* Blend all three RGB565 channels in parallel, with alpha in [0,32]. */
static inline __attribute__((always_inline)) Pixel tint(U dst,U src,U alpha)
{
    const U mask=0x07e0f81f;
    dst=(dst|dst<<16)&mask;
    src=(src|src<<16)&mask;
    U mix=(dst+(((src-dst)*alpha)>>5))&mask;
    return (Pixel)(mix|(mix>>16));
}

static inline void dot(Pixel *p,int x,int y,Pixel color,int alpha)
{
    if((U)x<WIDTH && (U)y<HEIGHT && alpha>0) {
        Pixel *q=p+y*WIDTH+x;
        *q=tint(*q,color,alpha);
    }
}

/* A few drifting banks with independently moving crests. Work in short
   spans so only the pixels inside a wisp need to be blended. */
static void clouds(Pixel *p,int kind,int camera_x,int camera_y,U ms,int fade)
{
    int mist=kind==MIST;
    int count=mist?8:4;
    int power=mist?11:kind==LEAVES?5:6;
    Pixel color=mist?0xd73e:kind==LEAVES?0xcf1c:kind==SAND?0xe4e9:0x5289;
    for(int i=0;i<count;i++) {
        U s=seed_for(1957+i),phase=(ms>>5)+(s>>16);
        int cx=wrap(i*237+(int)(ms>>(i%2+6))-camera_x/6,768)-144;
        int cy=wrap(i*113-camera_y/9,352)-40+wave(phase>>1)/6;
        int radius=(mist?22:12)+(int)(s&7);
        int left=large(0,cx-120),right=small(WIDTH,cx+120);
        for(int x=left;x<right;x+=4) {
            int center=cy+wave(x+phase)/8+wave(x*3-(phase>>1))/20;
            int edge=120-abs(x-cx);
            int peak=power*fade*edge/(32*120);
            if(!peak) continue;
            int start=large(0,center-radius),stop=small(HEIGHT,center+radius);
            int step=(peak<<8)/radius;
            int span=small(4,right-x);
            for(int y=start;y<stop;y++) {
                int a=(step*(radius-abs(y-center))+128)>>8;
                if(!a) continue;
                Pixel *q=p+y*WIDTH+x;
                for(int j=0;j<span;j++) q[j]=tint(q[j],color,a);
            }
        }
    }
}

/* Low-amplitude heat shimmer. Reading toward the unmodified part of each
   scanline avoids copying a second image and avoids cumulative distortion. */
static void shimmer(Pixel *p,U ms,int fade)
{
    for(int y=0;y<HEIGHT;y++) {
        int offset=wave(y*3+ms/11);
        int a=(abs(offset)-52)*fade/32;
        if(a<=0) continue;
        int d=offset<0?-1:1;
        /* Refract a drifting strip of air instead of the entire scanline. */
        int left=WIDTH/2-72+wave(ms/25+y)/2;
        int right=left+144;
        Pixel *row=p+y*WIDTH;
        for(int x=d>0?left:right-1;x>=left && x<right;x+=d)
            row[x]=tint(row[x],row[x+d],a);
    }
}

/* Put embers on orange lava rather than water or grey stone. Their tracks
   follow the camera so they stay attached to their source while walking. */
static void embers(Pixel *p,U map,int cx,int cy,U ms,int fade)
{
    for(int i=0;i<320;i++) {
        U s=seed_for(map*131+i);
        int x=(int)((s-cx)&511),y=wrap((int)(s>>16)-cy,336);
        if(x>=WIDTH || y>=HEIGHT) continue;
        Pixel c=p[y*WIDTH+x];
        int r=c>>11,g=(c>>6)&31,b=c&31;
        if(r<15 || r<=g+4 || g<=b+1) continue;
        int age=((ms>>4)+(s>>9))&255;
        int a=(128-abs(age-128))*fade>>7;
        y-=age*(60+(int)(s&63))>>8;
        x+=wave(ms/16+s)/10;
        dot(p,x,y+2,0xfa02,a/4);
        dot(p,x,y+1,0xfc60,a*2/3);
        dot(p,x,y,0xff50,a);
        dot(p,x-1,y,0xfc00,a/3);
        dot(p,x+1,y,0xfc00,a/3);
    }
}

static void rain(Pixel *p,int x,int y,int depth,const uint8_t *alpha)
{
    int length=4+depth*2;
    int end=small(length,HEIGHT-y);
    for(int j=large(0,-y);j<end;j++) {
        int a=alpha[j];
        int xx=x-(j>>2);
        /* Cool edge for contrast against the town's pale stone roads. */
        if(depth>=3) dot(p,xx+1,y+j,0x32d1,a/3);
        dot(p,xx,y+j,0xd77f,a);
        if((j&3)==3) dot(p,xx-1,y+j,0xe7bf,a/2);
    }
}

static void ripples(Pixel *p,int cx,int cy,U ms,int fade)
{
    for(int i=0;i<22;i++) {
        U t=ms+i*1187u;
        U s=seed_for((t>>10)+i*361);
        int age=t&1023;
        if(age>=445) continue;
        int x=(int)((s-cx)&511)-16,y=wrap((int)(s>>16)-cy,HEIGHT);
        int r=1+(age>>7),a=(445-age)*fade/1024;
        dot(p,x-r,y,0xd75f,a); dot(p,x+r,y,0xd75f,a);
        for(int j=1-r;j<r;j++) {
            dot(p,x+j,y-1,0xc6ff,a/2);
            dot(p,x+j,y+1,0xe7bf,a);
        }
    }
}

void weather_draw(Pixel *p,U map_id,int camera_x,int camera_y,U ms)
{
    static U last_map,epoch;
    if(map_id!=last_map) { last_map=map_id; epoch=ms; }
    int kind=weather_for_map(map_id);
    if(!p || kind==CLEAR) return;
    U elapsed=ms-epoch;
    int fade=elapsed>=1400?32:(int)(elapsed*32/1400);
    if(!fade) return;
    int oasis=map_id==788 || map_id==792;
    if(kind==VOLCANIC || kind==SAND) shimmer(p,elapsed,fade);
    if(kind==VOLCANIC) embers(p,map_id,camera_x,camera_y,elapsed,fade);
    if(kind!=RAIN && kind!=SNOW)
        clouds(p,kind,camera_x,camera_y,elapsed,oasis?fade/2:fade);
    if(kind==MIST) return;
    if(kind==RAIN) ripples(p,camera_x,camera_y,elapsed,fade);

    int count=kind==RAIN?176:kind==SNOW?128:kind==LEAVES?43:oasis?56:113;
    U t=elapsed>>3;
    int drift_x[4],drift_y[4];
    uint8_t rain_alpha[4][12];
    for(int depth=1;depth<=4;depth++) {
        int speed=kind==RAIN?146+depth*36:kind==SNOW?13+depth*7:
                  kind==LEAVES?17+depth*4:kind==SAND?0:7+depth*3;
        int wind=kind==RAIN?-(31+depth*7):kind==SAND?40+depth*11:7+depth*4;
        int drift=(int)(t*(U)abs(wind)>>7);
        drift_x[depth-1]=(wind<0?-drift:drift)-camera_x*depth/9;
        drift_y[depth-1]=(int)(t*(U)speed>>7)-camera_y*depth/11;
        if(kind==RAIN) {
            int length=4+depth*2;
            int opacity=(14+depth*4)*fade>>5;
            for(int j=0;j<length;j++) rain_alpha[depth-1][j]=opacity*(j+5)/(length+4);
        }
    }
    U sway_phase=elapsed/22;
    for(int i=0;i<count;i++) {
        U s=seed_for(map_id*97+i+17);
        int depth=1+((s>>9)&3);
        int x=(s&511)+drift_x[depth-1];
        int y=(int)(s>>16)+drift_y[depth-1];
        int sway=0;
        if(kind!=RAIN) {
            sway=wave(sway_phase+(s>>8));
            if(kind==SAND) y+=sway/18;
            else x+=sway/7;
        }
        x=(x&511)-16;
        y=wrap(y,320)-24;
        if(kind==RAIN) rain(p,x,y,depth,rain_alpha[depth-1]);
        else if(kind==SNOW) {
            dot(p,x,y,0xffff,(20+depth*3)*fade>>5);
            if(depth>=2) {
                dot(p,x+1,y+1,0x54bb,fade/2);
                dot(p,x+1,y,0xdf7f,fade*3/4);
                dot(p,x,y+1,0xefff,fade*3/4);
                if(depth==4) {
                    dot(p,x-1,y,0xefbf,fade*3/4);
                    dot(p,x,y-1,0xefff,fade*3/4);
                }
            }
        } else if(kind==LEAVES) {
            static const Pixel leaves[]={0xfe46,0xb606,0xeb62};
            Pixel leaf=leaves[s%3];
            int d=sway<0?1:-1;
            dot(p,x,y+1,0x4981,fade*3/4);
            if(depth>=3) dot(p,x-1,y+1,0x4981,fade/2);
            dot(p,x,y,leaf,fade);
            dot(p,x+1,y+d,leaf,fade*3/4);
            if(abs(sway)>20) {
                dot(p,x-1,y-d,leaf,fade*3/4);
                dot(p,x+1,y,0xff4b,fade*3/4);
                if(depth>=3) dot(p,x-1,y,leaf,fade);
            }
        } else if(kind==SAND) {
            if((U)x>=WIDTH || (U)y>=HEIGHT) continue;
            Pixel c=p[y*WIDTH+x];
            if((c&31)>(c>>11)+2 && ((c>>6)&31)>(c>>11)+1) continue;
            for(int j=0;j<=depth;j++)
                dot(p,x-j,y,0xbae3,(18-j*3)*fade>>5);
            if(depth>=3) dot(p,x,y-1,0xff94,fade/2);
        } else {
            dot(p,x,y,0xadae,fade/2);
            if(depth==4) dot(p,x+1,y,0x632c,fade/2);
        }
    }
}
