#include "port.h"

Surface surfaces[CANVASES];
static Pixel permanent[2][PIXELS] __attribute__((section(".pool"),aligned(32)));
int dirty;
typedef struct __attribute__((packed, may_alias)) { U word; } UnalignedWord;

static Pixel color(U bgr)
{
    return ((bgr&248)<<8) | ((bgr>>5)&0x7e0) | ((bgr>>19)&31);
}

void copy_pixels(Pixel *dst,const Pixel *src,int count)
{
    if (dst==src || count<=0) return;
    if((U)dst&2) { *dst++=*src++; --count; }
    if(!((U)src&2)) {
        U *d=(U *)dst;
        const U *s=(const U *)src;
        while(count>=16) {
            U a=s[0],b=s[1],c=s[2],e=s[3],f=s[4],g=s[5],h=s[6],i=s[7];
            d[0]=a;d[1]=b;d[2]=c;d[3]=e;d[4]=f;d[5]=g;d[6]=h;d[7]=i;
            count-=16; d+=8; s+=8;
        }
        dst=(Pixel *)d;
        src=(const Pixel *)s;
    } else {
        /* A one-pixel camera shift misaligns the source. GCC uses MIPS
           unaligned word loads while the destination stays aligned. */
        U *d=(U *)dst;
        const UnalignedWord *s=(const UnalignedWord *)src;
        while(count>=8) {
            U a=s[0].word,b=s[1].word,c=s[2].word,e=s[3].word;
            d[0]=a;d[1]=b;d[2]=c;d[3]=e;
            count-=8;d+=4;s+=4;
        }
        dst=(Pixel *)d;
        src=(const Pixel *)s;
    }
    while(count-->0) *dst++=*src++;
}

void fill(Pixel *p,int x,int y,int w,int h,Pixel c)
{
    int right=small(x+w,WIDTH),bottom=small(y+h,HEIGHT);
    x=large(x,0);
    if(right<=x) return;
    for(int row=large(0,y);row<bottom;row++) {
        Pixel *d=p+row*WIDTH+x;
        int n=right-x;
        if((U)d&2) { *d++=c; n--; }
        U pair=c|((U)c<<16);
        for(;n>=2;n-=2,d+=2) *(U *)d=pair;
        if(n) *d=c;
    }
}

static void region(Pixel *dst,Pixel *src,int dx,int dy,int w,int h,int sx,int sy)
{
    int l=large(0,large(-dx,-sx)), t=large(0,large(-dy,-sy));
    w=small(w,WIDTH-large(sx,dx))-l;
    h=small(h,HEIGHT-large(sy,dy))-t;
    if(w<=0||h<=0) return;
    int step=1;
    if(dst==src && dy>sy) {t+=h-1; step=-1;}
    for(int i=t;h--;i+=step) {
        Pixel *d=dst+(dy+i)*WIDTH+(dx+l),*s=src+(sy+i)*WIDTH+(sx+l);
        if (dst==src && dy==sy && dx>sx) {
            for(int j=w-1;j>=0;--j) d[j]=s[j];
        } else copy_pixels(d,s,w);
    }
}

typedef struct {U key; uint8_t data[72];} Glyph;
static Glyph glyphs[512] __attribute__((section(".directory")));
/* Read the GB2312 rows (including punctuation) sequentially once.
   Rare characters and allocation failures keep using the glyph cache. */
enum { FIRST_GLYPH=(0xa1-0x81)*190, FONT_COUNT=(0xf8-0xa1)*190 };
static uint8_t *dialogue_font[2];

void dialogue_fonts_load(void)
{
    for(int i=0;i<2;i++) {
        U stride=i?32:24, bytes=FONT_COUNT*stride;
        U start=(i?fonts[2]:fonts[1]+0x1a84b0)+FIRST_GLYPH*stride;
        uint8_t *data=game_alloc(bytes);
        if(data && !read_at(start,data,bytes)) {game_free(data);data=NULL;}
        dialogue_font[i]=data;
    }
}

static const uint8_t *glyph(unsigned code,int h)
{
    U key=code|((U)h<<16);
    Glyph *g=glyphs+((key*2654435761u)>>23);
    if (g->key==key) return g->data;
    U off,len;
    if (code<=127) {
        len=h==24?48:(U)h;
        off=fonts[0]+(h==12?0:h==16?3072:7168)+code*len;
    } else {
        unsigned l=code>>8,r=code&255;
        if (l<129 || l>254 || r<64 || r>254 || r==127) return NULL;
        U ix=l*190+r-(r<128?0x5ffe:0x5fff);
        len=h==24?72:(U)h*2;
        if(h!=24 && ix-FIRST_GLYPH<FONT_COUNT && dialogue_font[h==16])
            return dialogue_font[h==16]+(ix-FIRST_GLYPH)*len;
        off=fonts[h==16?2:1]+(h==12?0x1a84b0:0)+ix*len;
    }
    if(!read_at(off,g->data,len)) {g->key=0; return NULL;}
    g->key=key;
    return g->data;
}

void text(Pixel *p,int x,int y,int h,Pixel fg,int bg,const char *s)
{
    const uint8_t *q=(const uint8_t *)s;
    while(q && *q && x<WIDTH) {
        unsigned code=*q++;
        if (code>=128 && *q) code=code*256+*q++;
        int w=code>127?h:h/2, stride=(w+7)/8;
        const uint8_t *bits=glyph(code,h);
        if(bits) for(int j=large(0,-y);j<h && j+y<HEIGHT;++j) {
            for(int i=large(0,-x);i<w && i+x<WIDTH;++i) {
                int on=bits[j*stride+i/8]&(128>>(i&7));
                if(on || bg>=0) p[(y+j)*WIDTH+(x+i)]=on?fg:(Pixel)bg;
            }
        }
        x+=w;
    }
}

void screen_init(void)
{
    surfaces[0]=(Surface){permanent[0],0xffff,0,12};
    dirty=1;
}

void screen_close(void)
{
    for(int i=2;i<CANVASES;i++) {
        game_free(surfaces[i].p);
        surfaces[i].p=NULL;
    }
}

void screen_present(void)
{
    if(!dirty) return;
    dirty=0;
    Pixel *lcd=h2_framebuffer();
    if (!lcd) return;
    copy_pixels(lcd,surfaces[0].p,PIXELS);
    h2_present_full();
}

static void line(Pixel *p,int x,int y,int x2,int y2,Pixel c)
{
    int dx=abs(x2-x),dy=-abs(y2-y),sx=x<x2?1:-1,sy=y<y2?1:-1,err=dx+dy;
    for(;;) {
        if((unsigned)x<WIDTH && (unsigned)y<HEIGHT) p[y*WIDTH+x]=c;
        if(x==x2 && y==y2) break;
        int e=2*err;
        if(e>=dy){err+=dy; x+=sx;}
        if(e<=dx){err+=dx; y+=sy;}
    }
}

U graphic_call(U op,const U *a)
{
    U id;
    switch(op) {
    case 0x898:
        for(int i=1;i<CANVASES;i++) if(!surfaces[i].p) {
            Pixel *pixels=i==1?permanent[1]:game_alloc(PIXELS*2);
            if(!pixels) return 0;
            surfaces[i]=(Surface){pixels,0xffff,0,12};
            fill(pixels,0,0,WIDTH,HEIGHT,0);
            return i;
        }
        return 0;
    case 0x89c:case 0x8a0:case 0x8bc: id=a[0];break;
    case 0x8a8:case 0x8dc:case 0x8e0: id=a[6];break;
    case 0x8e4: id=a[5];break;
    case 0x8c0: id=a[4];break;
    case 0x910:case 0x914: id=a[3];break;
    case 0x8f4: return 0;
    default: id=a[1]; break;
    }
    if(id>=CANVASES || !surfaces[id].p) return 0;
    Surface *s=surfaces+id;
    Pixel *p=s->p;
    if(!id) dirty=1;
    int x=(int16_t)a[0],y=(int16_t)a[1],r=(int16_t)a[2],b=(int16_t)a[3];
    switch(op) {
    case 0x89c:
        if(id>1) game_free(p);
        if(id) s->p=NULL;
        break;
    case 0x8a0:
        if(a[1]<CANVASES && surfaces[a[1]].p) copy_pixels(p,surfaces[a[1]].p,PIXELS);
        break;
    case 0x8a8:
        if(a[7]<CANVASES && surfaces[a[7]].p)
            region(p,surfaces[a[7]].p,x,y,r,b,(short)a[4],(short)a[5]);
        break;
    case 0x8bc: fill(p,0,0,WIDTH,HEIGHT,0xffff); break;
    case 0x8c0:
        for(int j=large(0,y);j<=b && j<HEIGHT;j++) for(int i=large(0,x);i<=r && i<WIDTH;i++)
            p[j*WIDTH+i]^=0xffff;
        break;
    case 0x8dc: line(p,x,y,r,b,color(a[4])); break;
    case 0x8e0:
        line(p,x,y,r,y,color(a[4])); line(p,x,b,r,b,color(a[4]));
        line(p,x,y,x,b,color(a[4])); line(p,r,y,r,b,color(a[4])); break;
    case 0x8e4: fill(p,small(x,r),small(y,b),abs(x-r)+1,abs(y-b)+1,color(a[4]));break;
    case 0x8fc: s->bg=color(a[0]); break;
    case 0x900: s->fg=color(a[0]); break;
    case 0x908: s->font=a[0]<3?12:a[0]<6?16:24;break;
    case 0x910: case 0x914:
        text(p,x,y,s->font,s->fg,(op==0x910 || a[4]==1)?-1:s->bg,(char *)a[2]);break;
    }
    return 1;
}
