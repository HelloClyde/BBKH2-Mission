"""Run the packaged BDA in the H2 V3.20 firmware test bench.

The external H2 lab provides verify_sdk.py and original recovery firmware.
Game state is observed, never injected. Pen state and PCM terminate at
the kernel/device interface. A, B, C are independent temporary FAT volumes.
"""
from pathlib import Path
from io import BytesIO
import hashlib, struct, sys, os, tempfile, argparse, bisect
from elftools.elf.elffile import ELFFile
from PIL import Image
from unicorn import UC_HOOK_CODE, UC_HOOK_MEM_INVALID, UC_HOOK_MEM_READ, UC_HOOK_MEM_WRITE
from unicorn.mips_const import UC_MIPS_REG_PC,UC_MIPS_REG_RA,UC_MIPS_REG_SP,UC_MIPS_REG_V0
from pyfatfs.PyFat import PyFat
from pyfatfs.PyFatFS import PyFatFS, PyFatBytesIOFS
p=argparse.ArgumentParser()
p.add_argument("--lab",type=Path,default=Path(os.environ.get("H2_LAB",".")))
p.add_argument("--board",type=int,default=4720)
p.add_argument("--firmware",type=Path)
p.add_argument("--actions",default="8:399,97 23:365,245 50:247,125 75:244,130 100:240,120")
p.add_argument("--ticks",type=int,default=135)
p.add_argument("--trace",action="store_true")
p.add_argument("--empty-data",action="store_true",help="Boot with an empty B drive")
p.add_argument("--busy-clock",action="store_true",help="Start with TCU5 already in use")
p.add_argument("--snap",default="4,18,35,64,90,125")
args=p.parse_args()
sys.path.insert(0,str(args.lab.resolve()))
import verify_sdk as v
import verify_sd as sd

root=Path(__file__).resolve().parents[1]
build=root/"build"
game="使命.bda"
bda=(root/"dist"/"程序"/game).read_bytes()
data_dir="应用/数据/使命"
pak=root/"dist"/data_dir/"MISSION.PAK"
payload=v.read_payload(bda)
board=args.board
out=build/(f"test-{board}"+("-empty" if args.empty_data else "-busy" if args.busy_clock else ""))
out.mkdir(exist_ok=True)
with (build/"mission.elf").open("rb") as f:
    sym={s.name:s.entry.st_value for s in ELFFile(f).get_section_by_name(".symtab").iter_symbols() if s.name}
functions=sorted((x,n) for n,x in sym.items() if 0x81c30040<=x<sym["__h2_bss_start"])
def where(pc):
    i=bisect.bisect_right(functions,(pc,"~"))-1
    return hex(pc) if i<0 else f"{functions[i][1]}+{pc-functions[i][0]:x} ({pc:08x})"

class Timer(v.GbaHardware):
    """Use the SDK TCU model without installing a second codec/DMA model."""
    def __init__(self,machine):
        self.machine=machine
        machine.uc.mem_map(0x10000000,0x3000)
        machine.uc.hook_add(UC_HOOK_MEM_WRITE,self.tcu_write,begin=0x10002000,end=0x100020ff)
        self.clock_at(0)
        if args.busy_clock:
            machine.word(self.TCU+0x10,self.TCU5)

class Machine(v.SdkMachine):
    def call(self,address,*arguments):
        if not hasattr(self,"ready"):
            return super().call(address,*arguments)
        self.uc.reg_write(UC_MIPS_REG_RA,sd.END)
        self.uc.reg_write(UC_MIPS_REG_SP,sd.STACK)
        for i,reg in enumerate(v.ARGUMENTS):
            self.uc.reg_write(reg,arguments[i] if i<len(arguments) else 0)
        self.uc.emu_start(address,sd.END,timeout=300_000_000 if args.ticks>9000 else 120_000_000)
        pc=self.uc.reg_read(UC_MIPS_REG_PC)
        if self.stop: return 1
        assert pc==sd.END and self.uc.reg_read(UC_MIPS_REG_SP)==sd.STACK,where(pc)
        return self.uc.reg_read(UC_MIPS_REG_V0)

    def setup(self):
        # The SDK's default test allocator never reuses freed blocks. Use
        # V3.20's own allocator and release functions for repeated loads.
        v.check_native_heap(self)
        self.tick=0
        self.stop=False
        self.timer=Timer(self)
        self.delays=0
        self.audio=self.played=0
        self.title_pcm=bytearray()
        self.loading=False
        self.load_steps=[]
        self.world_frames=0
        self.world_lcd=set()
        self.frames=0
        self.snap={int(s) for s in args.snap.split(",") if s}
        self.actions_by_tick={}
        self.ready=True
        self.touch_point=(0,0)
        self.manual=False
        self.gpio=bytes(6)
        self.lastworld=-1
        for item in args.actions.split():
            t,token=item.split(":")
            token,sep,n=token.partition("/")
            for i in range(int(n or 2)):self.actions_by_tick[int(t)+i]=token
        _,ui,k=self.config["tables"]
        self.extra_hook(self.word(k+0x50),self.fallback_delay)
        self.lcd={4720:0x81f7c000,4750:0x81f7a000}[board]
        self.word(self.profile["display"],self.lcd|0x20000000)
        if board==4750:
            # eMMC firmware also uses DMA channel 1 for large FAT transfers.
            self.uc.mem_map(0x13020000,0x1000)
            def complete_dma(uc,access,reg,size,value,_):
                control=self.word(reg)
                if control&1 and not control&8:
                    source,destination,n=struct.unpack("<3I",self.read(reg-16,12))
                    n*=(4,1,2,16,32)[(self.word(reg+4)>>8)&7]
                    assert 0<n<=0x100000
                    self.write(destination,self.read(source,n))
                    self.word(reg,(control|8)&~1)
            self.uc.hook_add(UC_HOOK_MEM_READ,complete_dma,begin=0x13020030,end=0x13020033)
        self.extra_hook(self.word(k+0x90),self.pen)
        self.extra_hook(self.word(k+0x8c),self.buttons)
        self.extra_hook(self.word(k+0x380),lambda *_:0)
        def watch(a,cb):
            self.uc.hook_add(UC_HOOK_CODE,cb,begin=a,end=a)
        # Read the LCD after the kernel has copied the draw buffer.
        self.present_returns=set()
        def on_present(uc,*_):
            pc=uc.reg_read(UC_MIPS_REG_RA)
            if pc not in self.present_returns:
                self.present_returns.add(pc)
                watch(pc,self.present)
        watch(self.word(k+0x88),on_present)
        self.uc.hook_add(UC_HOOK_MEM_INVALID,self.bad)
        media=self.word(v.ENTRY-0x34)
        for off,func in ((0xe8,self.open_pcm),(0xf8,self.progress),(0x100,lambda *_:1),
                         (0x104,self.discard),(0x110,self.play)):
            self.extra_hook(self.word(media+off),func)
        self.seen=[]
        def report(uc,pc,*_):
            tag=self.lookup[pc]
            if tag=="show_load_step":
                self.loading=True
            elif tag=="world_render_frame":
                self.world_frames+=1
            self.seen.append((self.tick,tag,uc.reg_read(v.ARGUMENTS[0])))
            if args.trace or tag in ('world_session_run','savegame_load','savegame_write','mission_keyboard','system_menu_run','prompt'):
                print("call",self.tick,tag,hex(uc.reg_read(v.ARGUMENTS[0])),flush=True)
        self.lookup={}
        for name in ("mission_main","game_entry","pack_open","title_menu_run","world_session_run","savegame_load",
                     "world_render_frame","show_load_step","savegame_write","mission_keyboard","system_menu_run","prompt","dialog_notice_show",
                     "inventory_dialog_run","character_dialog_run","skills_dialog_run","map_enter","quest_dialog_run",
                     "settings_dialog_run","player_select_pointer_target","skill_cast","game_session_shutdown","native_trap",
                     "world_interact_at_player","player_update_skill_animation","script_start_scenario","game_request_exit"):
            if name in sym:
                self.lookup[sym[name]]=name
                watch(sym[name],report)
        if args.trace:
            def onopen(uc,pc,*_):
                print("open",self.string(uc.reg_read(v.ARGUMENTS[0])),flush=True)
            watch(self.word(self.config["tables"][0]),onopen)

    def buttons(self,p,*_):
        self.write(p,self.gpio)
        return 1
    def fallback_delay(self,us,*_):
        if us==1000: self.delays+=1
        return 0
    def open_pcm(self,handle,fmt,*_):
        assert struct.unpack("<3I",self.read(fmt,12))==(1,11025,16)
        self.word(handle,self.pcm_handle)
        return self.discard()
    def discard(self,*_):
        self.audio=self.played=0
        return 0
    def progress(self,h,p,*_):
        self.word(p,self.played)
        return 0
    def play(self,h,data,size,*_):
        self.audio+=size
        pcm=self.read(data,size)
        if self.tick<min(self.actions_by_tick,default=args.ticks):
            self.title_pcm.extend(pcm)
        if any(pcm): self.music=True
        return size
    def present(self,*_):
        self.frames+=1
        if self.loading:
            self.loading=False
            self.load_steps.append(self.read(self.lcd+(248*480+165)*2,300))
            if len(self.load_steps) in (1,5,10): self.capture(f"loading-{len(self.load_steps)}")
        elif self.world_frames:
            self.world_lcd.add(hash(self.read(self.lcd,480*272*2)))
    def bad(self,uc,kind,addr,size,val,*_):
        print("unmapped",kind,hex(addr),size,val,flush=True)
        return False
    def capture(self,name):
        raw=self.read(self.lcd,480*272*2)
        Image.frombytes("RGB",(480,272),raw,"raw","BGR;16").save(out/f"{name}.png")
    def pen(self,*_):
        self.tick+=1
        t=self.tick
        # Do not advance GUI time. The game owns an independent frame clock.
        if not args.busy_clock:
            self.timer.clock_at((t*8192+99)//100)
        rate=1000 if args.busy_clock else 100
        due=t*11025//rate-(t-1)*11025//rate
        self.played=min(self.audio,self.played+2*due)
        token=self.actions_by_tick.get(t,"")
        world=self.word(sym['mission_world'])
        if world!=self.lastworld or t in self.snap or token!=self.actions_by_tick.get(t-1,""):
            self.lastworld=world
            print(t,"frames",self.frames,"world",world,"map",self.u16(addr_map),
                  "xy",self.pos(),"combat",self.state(),"input",token,flush=True)
            self.capture(f"{t:04d}")
        if t>=args.ticks:
            self.stop=True
            self.uc.emu_stop()
        self.gpio=bytes(6)
        if token and "," not in token:
            self.gpio=bytes(int(s in token) for s in "RL--EO")
            return 0
        if token:
            self.touch_point=tuple(map(int,token.split(",")))
            return 12 if self.actions_by_tick.get(t-1) else 11
        return 0
    def u16(self,addr):
        return struct.unpack("<H",self.read(addr,2))[0]
    def pos(self):
        return tuple(self.u16(addr) for addr in positions)
    def state(self):
        return tuple(self.read(addr,1)[0] for addr in state_fields)

import re
layout=(root/"native/compat/data_layout.h").read_text("utf-8")
def addr(name):
    return int(re.search(r"#define "+name+r" .*?(0x[0-9a-f]+)",layout)[1],16)
positions=[addr(n) for n in ("g_actors_world_x","g_actors_world_y")]
addr_map=addr("g_map_resource_id")
state_fields=[addr(n) for n in ("g_script_mode","g_actors_selected_skill","g_script_error")]

def new_fat(path,mib):
    path.touch()
    fat=PyFat()
    fat.mkfs(str(path),PyFat.FAT_TYPE_FAT16,size=mib*1024*1024)
    fat.close()

def device_volume(path):
    if board!=4720:
        return path.read_bytes()
    # NAND includes the 32-sector prefix in the FAT sector count.
    prefix=32*512
    disk=bytearray(prefix+path.stat().st_size)
    with path.open("rb") as f:
        assert f.readinto(memoryview(disk)[prefix:])==len(disk)-prefix
    if struct.unpack_from("<H",disk,prefix+0x13)[0]:
        struct.pack_into("<H",disk,prefix+0x13,len(disk)//512)
    else:
        struct.pack_into("<I",disk,prefix+0x20,len(disk)//512)
    return disk

def data_volume(folder):
    """Cache only the clean B: image. Each boot gets an independent copy."""
    if args.empty_data:
        new_fat(folder/"empty.img",16)
        return device_volume(folder/"empty.img")
    path=build/"mission-b.img"
    if not path.exists() or path.stat().st_mtime_ns < pak.stat().st_mtime_ns:
        tmp=folder/"b.img"
        new_fat(tmp,192)
        with PyFatFS(str(tmp)) as volume:
            volume.makedirs(data_dir)
            volume.writebytes(data_dir+"/"+pak.name,pak.read_bytes())
        tmp.replace(path)
    return device_volume(path)

def check_data_volume(disk):
    """Verify actual FAT entries after the game, including temporary saves."""
    with PyFatBytesIOFS(BytesIO(disk),offset=32*512 if board==4720 else 0) as fs:
        parent="/"
        for component in data_dir.split("/"):
            assert fs.listdir(parent)==[component], (parent,fs.listdir(parent))
            parent+=component+"/"
        files=sorted(fs.listdir(parent))
        if args.empty_data:
            assert not files, files
            print("Created", "B:"+parent.replace("/","\\"),flush=True)
            return
        assert fs.getsize(parent+pak.name)==pak.stat().st_size
        for name in files:
            if name==pak.name:
                continue
            size=fs.getsize(parent+name)
            if name=="SMH2.CFG":
                assert size==46, size
                print("Physical keys",hex(fs.readbytes(parent+name)[45]))
            else:
                assert re.fullmatch(r"SMH2(0[1-9]|1[0-2])\.SAV",name) and size>10000, (name,size)
        print("Data", "B:"+parent.replace("/","\\"), *files, flush=True)

def main():
    print("Board",board,"SHA256",hashlib.sha256(bda).hexdigest(),flush=True)
    parts=v.GUI_LOADER[board]
    b=v.BOARDS[board]
    img=v.read_segments(args.firmware or v.DEFAULT_ZIP,{b["record"]:b["digest"],parts[0]:parts[1]})
    with tempfile.TemporaryDirectory(dir=build) as folder:
        # Both internal drives must use the same cluster size in V3.20.
        # PyFat defaults to 8 sectors/cluster for 129-256 MiB FAT16 images.
        program=Path(folder)/"a.img"
        new_fat(program,16 if args.empty_data else 132)
        with PyFatFS(str(program)) as fs:
            fs.makedirs("应用/程序")
            fs.writebytes("应用/程序/"+game,bda)
        a=device_volume(program)
        writable=data_volume(Path(folder))
        c=v.fat_image(Path(folder)/"c.img",[],{})
    offset=32*512 if board==4720 else 0
    assert a[offset+13]==writable[offset+13]
    m=Machine(board,img[b["record"]],img[parts[0]],payload,(a,writable,c))
    del writable
    assert m.desktop_applications().get(game)=="使命"
    m.setup()
    try:
        res=m.launch(game,payload)
        print("stopped" if m.stop else "returned",res,"ticks",m.tick,"frames",m.frames,
              "nonzero PCM",getattr(m,"music",False),"syncs",m.syncs,flush=True)
        print("TitlePCM",len(m.title_pcm) if any(m.title_pcm) else 0,
              "load",len(m.load_steps),"unique",len(set(m.load_steps)),
              "worldFrames",m.world_frames,"LCD",len(m.world_lcd),"delays",m.delays,flush=True)
        if not m.stop:
            assert bool(m.word(m.timer.TCU+0x10)&m.timer.TCU5)==args.busy_clock
        assert m.launched and m.header_checked and m.frames
        if not m.stop: assert res==0
        assert m.disks[0]==a and m.disks[2]==c
        check_data_volume(m.disks[1])
    finally:
        print("pc",where(m.uc.reg_read(UC_MIPS_REG_PC)),"ra",where(m.uc.reg_read(UC_MIPS_REG_RA)),
              "sp",hex(m.uc.reg_read(UC_MIPS_REG_SP)), "recent",m.seen[-6:],flush=True)
        m.capture("last")
        (out/"calls.txt").write_text("\n".join(map(str,m.seen)))
if __name__=="__main__": main()
