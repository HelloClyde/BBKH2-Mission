"""Exercise the H2 V3.20 title with real PCM queue code and simulated DMA.

Use --lab <H2 lab> --board 4720 (or 4750) --ticks 14 for the idle test.
Use --ticks 1082 to check looping. A tick in this test is a DMA completion.
"""
import sys
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parents[1]))
from tools.verify import (v,sd,board,args,game,build,bda,payload,pak,
                          new_fat,device_volume,data_volume,PyFatFS,where)
from unicorn.mips_const import UC_MIPS_REG_PC, UC_MIPS_REG_RA, UC_MIPS_REG_SP
import struct, tempfile
from unicorn import UC_HOOK_CODE, UC_HOOK_MEM_READ

class TitleMachine(v.SdkMachine):
    """Leave the media table intact and observe PCM at the firmware driver."""
    def setup(self):
        v.check_native_heap(self)
        self.tick=0
        self.submitted=[]
        media=self.word(v.ENTRY-0x34)
        self.hardware=v.GbaHardware(self)
        self.hardware.complete_on_delay=True
        _,ui,k=self.config["tables"]
        self.lcd={4720:0x81f7c000,4750:0x81f7a000}[board]
        self.word(self.profile["display"],self.lcd|0x20000000)
        if board==4750:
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
        def report(uc,pc,*_):
            data,n = (uc.reg_read(v.ARGUMENTS[i]) for i in [1,2])
            self.submitted.append(self.read(data,n))
        self.uc.hook_add(UC_HOOK_CODE,report,begin=self.word(media+0x110),end=self.word(media+0x110))
    def buttons(self,p,*_):
        self.write(p,bytes(6))
        return 1
    def pen(self,*a):
        self.tick+=1
        if self.tick%32==0:
            self.uc.emu_stop()
        return 0

def main():
    parts=v.GUI_LOADER[board]
    b=v.BOARDS[board]
    img=v.read_segments(args.firmware or v.DEFAULT_ZIP,{b['record']:b['digest'],parts[0]:parts[1]})
    with tempfile.TemporaryDirectory(dir=build) as folder:
        program=Path(folder)/'a.img'
        new_fat(program,132)
        with PyFatFS(str(program)) as fs:
            fs.makedirs('应用/程序')
            fs.writebytes('应用/程序/'+game,bda)
        a=device_volume(program)
        writable=data_volume(Path(folder))
        c=v.fat_image(Path(folder)/'c.img',[],{})
    m=TitleMachine(board,img[b['record']],img[parts[0]],payload,(a,writable,c))
    assert m.desktop_applications().get(game)=='使命'
    m.setup()
    m.hardware.clock_at(0)
    # Start the stock loader and suspend its loop to deliver DMA interrupts.
    m.app_name=game
    m.payload=payload
    m.actions=iter(())
    m.header_checked=m.launched=False
    m.app_result=None
    m.write(m.profile['loader_ready'],struct.pack('<2I',1,1))
    m.write(v.APP_PATH,(v.DEST+game).encode('gbk')+b'\x00')
    m.uc.reg_write(UC_MIPS_REG_RA,sd.END)
    m.uc.reg_write(UC_MIPS_REG_SP,sd.STACK)
    for reg,val in zip(v.ARGUMENTS,(v.APP_PATH,0,0,0)):
        m.uc.reg_write(reg,val)
    addr=m.profile['loader']
    try:
        assert args.ticks>0 and not args.empty_data and not args.busy_clock
        for i in range(args.ticks):
            # Keep GUI time frozen. Even TCU5 stays still for the first 14 chunks.
            m.hardware.clock_at(max(0,i-13)*1024*8192//11025)
            m.uc.emu_start(addr,sd.END,timeout=10_000_000)
            assert m.tick==(i+1)*32,m.tick
            addr=m.uc.reg_read(UC_MIPS_REG_PC)
            gui=m.word(m.profile['tick_counter'])
            assert gui==0,gui
            source=m.word(m.hardware.DMA_SOURCE)
            assert source and any(m.read(source,2048)) and len(m.submitted)==i+2,(i,source,len(m.submitted))
            ctx=m.uc.context_save()
            m.hardware.complete_dma()
            m.uc.context_restore(ctx)
        samples=b''.join(m.submitted)
        with pak.open('rb') as f:
            f.seek(32+12*10001)
            ident,k,offset,length=struct.unpack('<HHII',f.read(12))
            f.seek(offset)
            assert ident==10001 and k==9 and length>0
            fmt='<'+str(len(samples)//2)+'h'
            pcm=struct.unpack(fmt,(f.read(length)*(1+len(samples)//length))[:len(samples)])
            expected=struct.pack(fmt,*(int(x*99/100) for x in pcm))
            assert samples==expected
        print(board,'GUI=0',m.tick,'pen polls, touches=0, real PCM queue+Dma-IRQ ',args.ticks,len(m.submitted),'chunks',len(samples),'bytes, matches title track',ident,'loops',len(samples)//length,'OK')
    finally:
        print('final',where(m.uc.reg_read(UC_MIPS_REG_PC)),where(m.uc.reg_read(UC_MIPS_REG_RA)))

if __name__=='__main__': main()
