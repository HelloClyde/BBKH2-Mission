#include "port.h"
#include "compat/data_layout.h"
#include "game/world/minimap_markers.h"

/* H2MM is built from the original PC overviews at the target pixel size.
   Expand just the active palette on entry. All markers use world pixels. */
enum { BORDER=4, MARGIN=4, MAX_W=90, MAX_H=66, TAB_W=40, TAB_H=22, TOUCH_MARGIN=4 };
typedef struct {
    uint16_t id, world_w, world_h;
    uint8_t w,h;
    U offset;
} MapEntry;
typedef struct { char signature[4]; U count; MapEntry items[]; } MapDirectory;
_Static_assert(sizeof(MapEntry)==12,"H2MM directory layout");
extern const MapDirectory mission_maps;
extern const uint8_t mission_maps_end[];
static const MapEntry *current;
static Pixel panel[(MAX_W+2*BORDER)*(MAX_H+2*BORDER)] __attribute__((aligned(4)));
static int collapsed, redraw;

void minimap_select(U id)
{
    current=NULL;
    redraw=0;
    if(!id) return;
    U bytes=(uintptr_t)mission_maps_end-(uintptr_t)&mission_maps;
    if(bytes<sizeof(MapDirectory) || memcmp(mission_maps.signature,"H2MM",4) ||
       mission_maps.count>(bytes-sizeof(MapDirectory))/sizeof(MapEntry)) return;
    for(U i=0;i<mission_maps.count;i++) {
        const MapEntry *m=mission_maps.items+i;
        if(m->id!=id) continue;
        U n=(m->w+2*BORDER)*(m->h+2*BORDER);
        if(!m->world_w || !m->world_h || m->w+2*BORDER<TAB_W || m->w>MAX_W ||
           m->h+2*BORDER<TAB_H || m->h>MAX_H || (m->offset&3) ||
           m->offset>bytes || bytes-m->offset<512+n) return;
        const Pixel *palette=(const Pixel *)((const uint8_t *)&mission_maps+m->offset);
        const uint8_t *indices=(const uint8_t *)(palette+256);
        for(U j=0;j<n;j++) panel[j]=palette[indices[j]];
        current=m;
        return;
    }
}

int minimap_hit(int x,int y)
{
    if(!current || (unsigned)x>=WIDTH || y<0) return 0;
    int w=collapsed?TAB_W:current->w+2*BORDER;
    int h=collapsed?TAB_H:current->h+2*BORDER;
    return x>=WIDTH-MARGIN-w-TOUCH_MARGIN && y<MARGIN+h+TOUCH_MARGIN;
}

void minimap_toggle(void)
{
    if(!current) return;
    collapsed=!collapsed;
    redraw=1;
}

int minimap_redraw_pending(void) {return redraw;}

static void draw_tab(Pixel *screen,int w,int h)
{
    int x=WIDTH-MARGIN-TAB_W;
    for(int row=0;row<TAB_H;row++) {
        Pixel *dst=screen+(row+MARGIN)*WIDTH+x;
        const Pixel *src=panel+(row<TAB_H/2?row:h-TAB_H+row)*w;
        copy_pixels(dst,src,TAB_W/2);
        copy_pixels(dst+TAB_W/2,src+w-TAB_W/2,TAB_W/2);
    }
    fill(screen,x+BORDER,MARGIN+BORDER,TAB_W-2*BORDER,TAB_H-2*BORDER,0x20e1);
    for(int i=-4;i<=4;i++)
        fill(screen,x+TAB_W/2+i,MARGIN+TAB_H/2+2-abs(i),1,2,0xfecb);
}

static int mx(int x)
{
    return small(current->world_w-1,large(0,x))*current->w/current->world_w;
}

static int my(int y)
{
    return small(current->world_h-1,large(0,y))*current->h/current->world_h;
}

static inline void mark(Pixel *map,int x,int y,Pixel color)
{
    if((U)x<current->w && (U)y<current->h) map[y*WIDTH+x]=color;
}

/* Coordinates for these rectangles have already been clipped by mx/my. */
static void outline(Pixel *map,int x,int y,int r,int b,Pixel c)
{
    for(int i=x;i<=r;i++) map[y*WIDTH+i]=map[b*WIDTH+i]=c;
    for(int j=y+1;j<b;j++) map[j*WIDTH+x]=map[j*WIDTH+r]=c;
}

static void draw_markers(Pixel *map)
{
    MapMarker list[MAX_MARKERS];
    unsigned count=world_minimap_markers(list);
    for(unsigned i=0;i<count;i++) {
        const MapMarker *m=list+i;
        if(m->kind!=MINIMAP_BOSS || m->left>=m->right || m->top>=m->bottom) continue;
        int l=mx(m->left),r=mx(m->right),t=my(m->top),b=my(m->bottom);
        for(int y=t+1;y<b;y++) for(int x=l+1;x<r;x++) {
            Pixel *dst=map+y*WIDTH+x;
            U base=*dst;
            /* 1/8 crimson tint, without bleeding between RGB565 channels. */
            *dst=(Pixel)(base-((base>>3)&0x18e3)+0x1821);
        }
        outline(map,l,t,r,b,0xf32a);
    }
    for(unsigned i=0;i<count;i++) {
        int x=mx(list[i].x),y=my(list[i].y);
        Pixel color=list[i].kind==MINIMAP_PORTAL?0x26ff:0xf9e7;
        for(int dy=-3;dy<=3;dy++) for(int dx=abs(dy)-3;dx<=3-abs(dy);dx++)
            mark(map,x+dx,y+dy,abs(dx)+abs(dy)==3?0x0861:color);
        mark(map,x,y-1,0xfffc);
    }
}

/* Eight isometric directions, down first. A dark keyline keeps the arrow
   readable on bright paths, ash and snow. */
static void player_arrow(Pixel *map,int x,int y,unsigned dir)
{
    static const int8_t vec[8][2]={{0,9},{-8,4},{-9,0},{-8,-4},{0,-9},{8,-4},{9,0},{8,4}};
    int dx=vec[dir&7][0],dy=vec[dir&7][1];
    for(int j=-4;j<=4;j++) for(int i=-4;i<=4;i++) {
        int forward=i*dx+j*dy,side=abs(j*dx-i*dy);
        if(forward< -25 || 2*side>37-forward) continue;
        Pixel c=forward< -16 || 2*side>20-forward ? 0x1040 : 0xfec4;
        if(forward>=0 && forward<17 && side<=4) c=0xfffb;
        mark(map,x+i,y+j,c);
    }
}

void minimap_draw(Pixel *screen)
{
    if(!current || !screen) return;
    redraw=0;
    int w=current->w+2*BORDER,h=current->h+2*BORDER;
    if(collapsed) {draw_tab(screen,w,h);return;}
    Pixel *dst=screen+MARGIN*WIDTH+WIDTH-MARGIN-w;
    for(int row=0;row<h;row++) copy_pixels(dst+row*WIDTH,panel+row*w,w);
    Pixel *map=dst+BORDER*WIDTH+BORDER;
    draw_markers(map);
    int x=(int16_t)g_camera_x,y=(int16_t)g_camera_y;
    outline(map,mx(x),my(y),mx(x+WIDTH-1),my(y+HEIGHT-1),0xf6af);
    U actor=g_active_actor_slot;
    if(actor<5) {
        int px=(int16_t)(&g_actors_world_x)[actor*0x3ec];
        int py=(int16_t)(&g_actors_world_y)[actor*0x3ec];
        player_arrow(map,mx(px),my(py),(&g_actors_facing)[actor*0x7d8]);
    }
}
