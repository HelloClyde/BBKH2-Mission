#include "port.h"
#include "game/resources/images.h"
#include "compat/data_layout.h"

/* Contiguous FIFO of native, cropped scanlines. Offsets are stable across
   scene changes. Drop a cache entry before reusing any part of its memory. */
enum { CACHE_BYTES=1024*1024, CACHED=512, BUCKETS=1024 };
static uint8_t cache[CACHE_BYTES] __attribute__((section(".pool"),aligned(8)));
typedef struct {U key,start; uint16_t next;} Tile;
static Tile tiles[CACHED];
/* IDs in the chains are one greater than the FIFO slot. Zero ends a chain. */
static uint16_t buckets[BUCKETS];
static unsigned head,tail,write_at;

/* Map atlases stay resident independently of transient character and UI
   frames. Each atlas is one contiguous range in the existing pack. */
enum { MAP_IMAGE_BUDGET=3*1024*1024, PRELOAD_CHUNK=64*1024, MAP_ATLAS_SLOTS=256 };
static uint8_t *map_images;
typedef struct {U id; const uint8_t *data;} MapAtlas;
static MapAtlas map_atlases[MAP_ATLAS_SLOTS];
/* Packed scanline tables can start 2 bytes off a word boundary when an
   atlas is read whole, although their RGB565 spans are always aligned. */
typedef struct __attribute__((packed, may_alias)) { U offset; } RowStart;

static MapAtlas *map_atlas_slot(U id)
{
    unsigned slot=(id*2654435761u)>>24;
    while(map_atlases[slot].id && map_atlases[slot].id!=id) slot=(slot+1)%MAP_ATLAS_SLOTS;
    return &map_atlases[slot];
}

void map_images_release(void)
{
    if(!map_images) return;
    memset(map_atlases,0,sizeof(map_atlases));
    game_free(map_images);
    map_images=NULL;
}

static U atlas_bytes(const Atlas *a)
{
    if(!a || a->offsets[a->count]<=a->offsets[0]) return 0;
    return a->offsets[a->count]-a->offsets[0];
}

void map_images_preload(const uint16_t *ids,unsigned count)
{
    map_images_release();
    if(count>MAP_ATLAS_SLOTS/2) count=MAP_ATLAS_SLOTS/2;
    U capacity=0;
    for(unsigned i=0;i<count;i++) {
        U size=atlas_bytes(atlas(ids[i]));
        if(size<=MAP_IMAGE_BUDGET-capacity) capacity+=(size+3)&~3u;
    }
    for(;capacity>=64*1024;capacity=(capacity/2)&~3u) {
        map_images=game_alloc(capacity);
        if(map_images) break;
    }
    if(!map_images) return;

    U used=0;
    for(unsigned i=0;i<count;i++) {
        U id=ids[i];
        const Atlas *a=atlas(id);
        U size=atlas_bytes(a);
        if(!size || size>capacity-used) continue;
        MapAtlas *slot=map_atlas_slot(id);
        if(slot->data) continue;
        U read=0;
        while(read<size) {
            U chunk=size-read;
            if(chunk>PRELOAD_CHUNK) chunk=PRELOAD_CHUNK;
            if(!read_at(a->offsets[0]+read,map_images+used+read,chunk)) break;
            read+=chunk;
            sound_pump();
        }
        if(read!=size) continue;
        *slot=(MapAtlas){id,map_images+used};
        used+=(size+3)&~3u;
    }
    if(!used) map_images_release();
}

static unsigned tile_bucket(U key)
{
    return ((key ^ (key>>11))*2654435761u)>>22;
}

static void evict_tile(void)
{
    unsigned slot=tail++%CACHED;
    Tile *tile=&tiles[slot];
    uint16_t *link=&buckets[tile_bucket(tile->key)];
    while(*link!=slot+1) link=&tiles[*link-1].next;
    *link=tile->next;
}

static const uint8_t *frame_data(U id,const Atlas *a,U n)
{
    if (n>=a->count) return NULL;
    U key=a->offsets[n],end=a->offsets[n+1],size=end-key;
    if (end<=key || size<4u*(1+a->height)) return NULL;
    const uint8_t *resident=map_images?map_atlas_slot(id)->data:NULL;
    if(resident) {
        U start=a->offsets[0];
        if(key<start || end>a->offsets[a->count] || ((key-start)&1)) return NULL;
        const uint8_t *data=resident+(key-start);
        const RowStart *rows=(const RowStart *)data;
        return rows[0].offset==4u*(a->height+1) && rows[a->height].offset==size?data:NULL;
    }
    if(size>CACHE_BYTES) return NULL;
    unsigned bucket=tile_bucket(key);
    for (unsigned id=buckets[bucket];id;) {
        const Tile *tile=&tiles[id-1];
        if(tile->key==key) return cache+tile->start%CACHE_BYTES;
        id=tile->next;
    }
    /* A monotonic unsigned offset accounts for the unused gap at wrap. */
    U left=CACHE_BYTES-write_at%CACHE_BYTES;
    if(size>left) write_at+=left;
    while(head!=tail) {
        Tile old=tiles[tail%CACHED];
        if (head-tail<CACHED && write_at-old.start<=CACHE_BYTES-size)
            break;
        evict_tile();
    }
    uint8_t *out=cache+write_at%CACHE_BYTES;
    if(!read_at(key,out,size)) return NULL;
    const U *rows=(const U *)out;
    if(rows[0]!=4u*(a->height+1) || rows[a->height]!=size) return NULL;
    unsigned slot=head++%CACHED;
    tiles[slot]=(Tile){key,write_at,buckets[bucket]};
    buckets[bucket]=slot+1;
    write_at+=(size+3)&~3u;
    return out;
}

static inline Pixel blend(U dst,U src,U alpha)
{
    /* 5+6+5-bit lanes in parallel, rounded to 32 levels of opacity. */
    const U mask=0x07e0f81f;
    dst=(dst|dst<<16)&mask;
    src=(src|src<<16)&mask;
    U c=(dst+(((src-dst)*alpha)>>5))&mask;
    return (Pixel)(c|(c>>16));
}

static void paint_tile(Pixel *p,U id,const Atlas *a,unsigned tile,int x,int y,
                       int l,int t,int r,int b,U opacity)
{
    const uint8_t *base=frame_data(id,a,tile);
    if (!base) return;
    const RowStart *row=(const RowStart *)base;
    U length=a->offsets[tile+1]-a->offsets[tile];
    for (int j=t;j<b;j++) {
        U begin=row[j].offset,end_row=row[j+1].offset;
        if(begin>=end_row || end_row>length || ((begin|end_row)&1)) continue;
        const Pixel *s=(const Pixel *)(base+begin), *end=(const Pixel *)(base+end_row);
        while(s+2<=end) {
            int start=*s++, tag=*s++, pitch=1+(tag>>15), n=tag&32767;
            if (start>=r || n*pitch>end-s) break;
            int first=large(start,l), count=small(start+n,r)-first;
            if (count>0) {
                Pixel *d=p+(y+j)*WIDTH+(x+first);
                const Pixel *source=s+(first-start)*pitch;
                if(pitch==1 && opacity==32) copy_pixels(d,source,count);
                else if(pitch==1) {
                    for(int i=0;i<count;i++) d[i]=blend(d[i],source[i],opacity);
                } else {
                    for(int i=0;i<count;i++)
                        d[i]=blend(d[i],source[2*i],(source[2*i+1]*opacity+127)/255);
                }
            }
            s+=n*pitch;
        }
    }
}

int mission_hit(U handle,U frame,int w,int h,int x,int y)
{
    const Atlas *a=atlas(handle);
    if(!a || a->width!=w || a->height!=h || frame>=a->count) return -1;
    const uint8_t *base=frame_data(handle,a,frame);
    if(!base) return -1;
    const RowStart *row=(const RowStart *)base;
    for(int j=large(0,y-1);j<small(h,y+2);++j) {
        U begin=row[j].offset,end_row=row[j+1].offset;
        if(begin>=end_row || end_row>row[h].offset || ((begin|end_row)&1)) continue;
        const Pixel *s=(const Pixel *)(base+begin), *end=(const Pixel *)(base+end_row);
        while(s+2<=end) {
            int start=*s++, tag=*s++, pitch=1+(tag>>15), n=tag&32767;
            if(n*pitch>end-s) return -1;
            for(int px=large(x-1,start);px<small(x+2,start+n);px++)
                if(pitch==1 || s[(px-start)*2+1]>=32) return 1;
            s+=n*pitch;
        }
    }
    return 0;
}

static const Atlas *image_info(U id)
{
    const Atlas *a=atlas(id);
    if(a){
        (&g_image_is_decoded)[id]=1;
        *(U *)(&g_decoded_images+id*12)=id;
    }
    return a;
}

U image_draw_blended(U id,short x,short y,short w,short h,short sx,short sy,U c,U flags,U opacity)
{
    (void)flags;
    if (c>=CANVASES || !surfaces[c].p || x>=WIDTH || y>=HEIGHT || x+w<=0 || y+h<=0 || !opacity) return 0;
    id&=0xffff;
    const Atlas *a=image_info(id);
    if(!a) return 0;
    int ox=x-sx,oy=y-sy;
    int l=large(0,large(sx,-ox)),t=large(0,large(sy,-oy));
    int r=small(a->sw,small(sx+w,WIDTH-ox)),b=small(a->sh,small(sy+h,HEIGHT-oy));
    if(l>=r || t>=b) return 0;
    int tw=a->width, th=a->height, columns=a->sw/tw;
    opacity=opacity>=100?32:(opacity*32+50)/100;
    for(int j=t/th;j*th<b;j++) for(int i=l/tw;i*tw<r;i++) {
        int u=i*tw,v=j*th;
        paint_tile(surfaces[c].p,id,a,j*columns+i,ox+u,oy+v,
                   large(0,l-u),large(0,t-v),small(tw,r-u),small(th,b-v),opacity);
    }
    if(!c) dirty=1;
    return 1;
}
U image_draw(U id,short x,short y,short w,short h,short sx,short sy,U c,U flags)
{
    return image_draw_blended(id,x,y,w,h,sx,sy,c,flags,100);
}
U image_frame_draw_blended(U id,uint16_t w,uint16_t h,U frame,short x,short y,U c,U flags,U opacity)
{
    const Atlas *a=atlas(id&0xffff);
    if(!a || !w || !h || w>a->sw) return 0;
    int cols=a->sw/w;
    frame&=0xffff;
    if(frame>=(U)cols*(a->sh/h)) return 0;
    return image_draw_blended(id,x,y,w,h,(frame%cols)*w,(frame/cols)*h,c,flags,opacity);
}
U image_frame_draw(U id,uint16_t w,uint16_t h,U frame,short x,short y,U c,U flags)
{
    return image_frame_draw_blended(id,w,h,frame,x,y,c,flags,100);
}
U image_count_grid_frames(U id,U w,U h,U flags)
{
    (void)flags;
    const Atlas *a=image_info(id&0xffff);
    w&=0xffff; h&=0xffff;
    return a && w && h?(a->sw/w)*(a->sh/h):0;
}
U image_release_decoded_frames(void)
{
    memset(&g_image_is_decoded,0,15001);
    return 0;
}
