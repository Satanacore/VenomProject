import re
import sys
from pathlib import Path

# Editable symbol table for Spider-Man (USA) N64 libultra + Neversoft boot functions
KNOWN_SYMBOLS = {
    0x80000400: "ramMain",
    0x80000870: "mainproc",
    0x80000AB4: "neversoft_pi_rom_read",
    0x80001408: "osSendMesg",
    0x800015BC: "osRecvMesg",
    0x80001694: "osSetThreadPri",
    0x80001728: "osYieldThread",
    0x800018A8: "osDestroyThread",
    0x80001A40: "osSetEventMesg",
    0x80001B40: "osCreateMesgQueue_ext",
    0x80001E70: "osInvalDCache",
    0x80001F20: "osInvalICache",
    0x80002CD0: "osWritebackDCacheAll",
    0x80002030: "osCreateMesgQueue",
    0x80002060: "osInitialize",
    0x8000291C: "osSetIntMask",
    0x80002C00: "__osDisableInt",
    0x80002CC0: "__osRestoreInt",
    0x80002EF0: "osSetEventMesg",
    0x80002FA0: "osAiSetFrequency",
    0x80003100: "osViBlack",
    0x80003170: "osCreatePiManager",
    0x800032B0: "osViSwapBuffer",
    0x80003610: "osViSetMode",
    0x80003750: "osContInit",
    0x800037A0: "osContStartReadData",
    0x800037D0: "osContGetReadData",
    0x800044C0: "osCreateThread",
    0x80004710: "osStartThread",
    0x80004FC0: "osRecvMesg",
    0x80005160: "osSendMesg",
    0x8000B3F0: "osCreateViManager",
    0x8000B760: "osViSetEvent",
    0x8000B7D0: "osViSetMode",
    0x8000B05C: "osSpTaskLoad",
    0x8000B1EC: "osSpTaskStartGo",
    0x8000B230: "osSpTaskYield",
    0x8000B270: "osSpTaskYielded",
}


def map_symbols(src_syms: Path, dst_syms: Path):
    text = src_syms.read_text(encoding="utf-8")
    mapped_count = 0
    for vram, name in KNOWN_SYMBOLS.items():
        hex_upper = f"0x{vram:08X}"
        hex_lower = f"0x{vram:08x}"
        pattern = re.compile(
            rf'(\{{\s*name\s*=\s*")[^"]+("\s*,\s*vram\s*=\s*(?:{hex_upper}|{hex_lower})\b)',
            re.IGNORECASE,
        )
        text, n = pattern.subn(rf'\g<1>{name}\g<2>', text)
        mapped_count += n
    text = re.sub(
        r'\{\s*name\s*=\s*"FUN_80000cf8"\s*,\s*vram\s*=\s*0x80000CF8\s*,\s*size\s*=\s*0x4\s*\}',
        '{ name = "neversoft_erz2_decompress", vram = 0x80000CF8, size = 0x648 }',
        text,
    )
    dst_syms.write_text(text, encoding="utf-8")
    print(f"[SYMS] Mapped {mapped_count} libultra/boot symbols -> {dst_syms}")


if __name__ == "__main__":
    here = Path(__file__).resolve().parent
    src = Path(sys.argv[1]) if len(sys.argv) > 1 else here / "spidey_syms.txt"
    dst = Path(sys.argv[2]) if len(sys.argv) > 2 else here / "spidey_syms_mapped.txt"
    map_symbols(src, dst)
