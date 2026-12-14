"""Build the native game and the A/B drive layout using the H2 V3.20 SDK."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import zipfile

ROOT = Path(__file__).resolve().parent
os.chdir(ROOT)
sys.path.insert(0, str(ROOT / "sdk"))
import h2_bda
from tools.pack import PAK, pack, pack_is_current

OUT = Path("dist/程序/使命.bda")
BUILD = Path("build")
ARCH = ["-EL", "-mips32", "-mabi=32", "-msoft-float", "-G0", "-mno-abicalls", "-fno-pic"]
FLAGS = [*ARCH, "-std=gnu11", "-finput-charset=UTF-8", "-fexec-charset=GBK",
         "-ffreestanding", "-fno-builtin", "-fno-stack-protector", "-ffunction-sections",
         "-fdata-sections", "-fno-strict-aliasing", "-fno-delete-null-pointer-checks",
         "-fwrapv", "-fsigned-char", "-ftrivial-auto-var-init=zero", "-g", "-Os",
         "-Isrc", "-Inative", "-Isdk/include"]
EXCLUDE = {"presentation.c", "map_view_control.c",
           "archive.c", "images.c"}


def compile_game(toolchain, clean, debug=False, profile=False, profile_input=None):
    tools = h2_bda.find_tools(toolchain)
    gcc = tools["gcc"]
    if profile_input:
        build_dir = BUILD / "profile-live" / f"{profile_input:08x}"
    else:
        build_dir = BUILD / "profile" if profile else BUILD / "h2-debug" / "mission" if debug else BUILD
    build_dir.mkdir(parents=True, exist_ok=True)
    header_dirs = ["sdk/include", "src", "native"]
    sources = [p for d in ("sdk/src", "src", "native") for p in sorted(Path(d).rglob("*"))
               if p.suffix in (".c", ".S") and (d != "native" or p.name not in EXCLUDE)]
    flags = FLAGS
    if profile:
        flags = [*flags, "-DMISSION_H2_PROFILE"]
    if profile_input:
        flags = [*flags, f"-DMISSION_PROFILE_INPUT={profile_input:#x}u"]
    if debug:
        header_dirs.append("h2-debug")
        sources.extend(Path("h2-debug", name) for name in
                       ("app.c", "service.c", "protocol.c", "mailbox.c", "emulator_link.c"))
        flags = [*FLAGS, "-DMISSION_H2_DEBUG", "-Ih2-debug"]
    headers = max(p.stat().st_mtime_ns for d in header_dirs for p in Path(d).rglob("*.h"))
    newest = max(headers,Path(__file__).stat().st_mtime_ns, gcc.stat().st_mtime_ns)

    def compile_unit(src):
        obj = build_dir / ("_".join(src.parts)+".o")
        modified = max(newest,src.stat().st_mtime_ns)
        if src == Path("src/minimap_data.S"):
            modified = max(modified,Path("data/minimap.bin").stat().st_mtime_ns)
        if clean or not obj.exists() or obj.stat().st_mtime_ns < modified:
            more = ["-Wall","-Wextra","-Werror"] if src.parts[0] in ("src", "h2-debug") else [
                "-Wno-address-of-packed-member","-Wno-stringop-overflow","-Wno-incompatible-pointer-types","-Wno-int-conversion"]
            subprocess.run([gcc,*(ARCH if src.suffix==".S" else flags+more),"-c",src,"-o",obj],check=True)
        return obj
    with ThreadPoolExecutor(max_workers=6) as pool:
        objects = list(pool.map(compile_unit,sources))
    elf = build_dir/"mission.elf"
    subprocess.run([gcc,*ARCH,"-nostdlib",f"-Wl,--gc-sections,--build-id=none,-Map={build_dir / 'mission.map'}",
                    "-T","src/h2.ld",*objects,"-lgcc","-o",elf],check=True)
    flat = build_dir/"mission.bin"
    subprocess.run([tools["objcopy"],"-O","binary",elf,flat],check=True)
    assert struct.unpack_from("<I",elf.read_bytes(),24)[0] == h2_bda.ENTRY
    raw = flat.read_bytes()
    title = "使命实测" if profile_input else "使命测帧" if profile else "使命调试" if debug else "使命"
    output = OUT.with_name(title + ".bda")
    art = Path("assets/icon.png")
    icons = (h2_bda.named_icons(art,title) if art.exists() else
             [h2_bda.default_icon(selected) for selected in (False,True)])
    bda = h2_bda.pack_native(raw+b"\0"*(-len(raw)%4), title=title, description=title + " H2 触屏版", icons=icons)
    header=bytearray(bda[:0x88])
    for i,mask in enumerate(b"DWRD"*11):
        header[i]^=mask
    base, size = h2_bda.HEADER_SIZE, h2_bda.ICON_SIZE
    start=base+size*2
    assert struct.unpack_from("<9I",header)==(0x004B4242,0x5D245562,0x01000102,
            h2_bda.BDA_CATEGORY,len(bda)-4,start,base,size,size)
    assert header[44:60].split(bytes(1))[0].decode("gbk")==title
    assert struct.unpack_from("<I",header,132)[0]==sum(header[:132])^0x322D464B
    assert all(bda[o:o+size]==icon for o,icon in zip((base,base+size),icons))
    assert bda[start:]==raw+bytes(-len(raw)%4)
    print("Payload SHA-256",hashlib.sha256(bda[start:]).hexdigest())
    h2_bda.write_output(output,bda)
    digest = hashlib.sha256(bda).hexdigest()
    if debug or profile:
        metadata = {"bda_sha256": digest, "elf_sha256": hashlib.sha256(elf.read_bytes()).hexdigest()}
        h2_bda.write_output(elf.with_suffix(".json"), (json.dumps(metadata, indent=2) + "\n").encode("ascii"))
    print(f"{output} {len(bda):,} bytes  SHA-256 {digest}")


def main():
    p=argparse.ArgumentParser()
    p.add_argument("--toolchain",type=Path,default=os.environ.get("H2_TOOLCHAIN") or None)
    p.add_argument("--clean",action="store_true")
    p.add_argument("--zip",action="store_true")
    mode = p.add_mutually_exclusive_group()
    mode.add_argument("--debug",action="store_true",help="Build the separate 使命调试.bda target with H2 Debug")
    mode.add_argument("--profile",action="store_true",help="Build 使命测帧.bda for sampling with resident H2 Debug")
    p.add_argument("--profile-input",type=lambda value: int(value,0),
                   help="Enable in-game test input at this resident H2 Debug scratch address")
    args=p.parse_args()
    if (args.debug or args.profile) and args.zip:
        p.error("The install ZIP is only available for the regular game")
    if args.profile_input is not None and (not args.profile or
            not 0x80004000 <= args.profile_input <= 0x81c30000-16 or args.profile_input & 3):
        p.error("--profile-input requires --profile and a word-aligned resident scratch address")
    if not args.toolchain and Path("sdk/.toolchain/bin").is_dir():
        args.toolchain=Path("sdk/.toolchain/bin")
    if not Path("native/compat/data_layout.h").exists():
        p.error("Run python prepare.py --fetch first")
    if args.debug and not Path("h2-debug/app.h").exists():
        p.error("Debug builds require a local h2-debug/ tree")
    compile_game(args.toolchain,args.clean,args.debug,args.profile,args.profile_input)
    if not args.zip:
        return
    if not pack_is_current():
        pack()
    if args.zip:
        target=Path("dist/使命-H2.zip")
        with zipfile.ZipFile(target,"w",zipfile.ZIP_DEFLATED,compresslevel=2) as z:
            z.write(OUT, "A盘/应用/程序/" + OUT.name)
            z.write(PAK, "B盘/" + PAK.relative_to(ROOT / "dist").as_posix())
            z.write("使用说明.txt")
        print(target,target.stat().st_size)

if __name__ == "__main__":
    main()
