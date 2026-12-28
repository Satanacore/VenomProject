import glob
import os
import subprocess

REPO_DIR = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
WORKSPACE_DIR = os.path.dirname(REPO_DIR)
RECOMP_DIR = os.path.join(WORKSPACE_DIR, "N64Recomp-src", "RecompiledFuncs")
TOML_SRC = os.path.join(REPO_DIR, "recomp", "spidey_launcher.toml")
N64RECOMP = os.path.join(WORKSPACE_DIR, "N64Recomp-src", "build", "Release", "N64Recomp.exe")

with open(TOML_SRC, "r", encoding="utf-8") as f:
    txt = f.read()

rom_abs = os.path.join(REPO_DIR, "Spider-Man_Uncompressed.z64").replace("\\", "/")
syms_abs = os.path.join(REPO_DIR, "spidey_syms_mapped.txt").replace("\\", "/")
out_abs = RECOMP_DIR.replace("\\", "/")

txt = txt.replace('rom_file_path = "Spider-Man_Uncompressed.z64"', f'rom_file_path = "{rom_abs}"')
txt = txt.replace('symbols_file_path = "spidey_syms_mapped.txt"', f'symbols_file_path = "{syms_abs}"')
txt = txt.replace('output_func_path = "../N64Recomp-src/RecompiledFuncs"', f'output_func_path = "{out_abs}"')

tmp_toml = os.path.join(REPO_DIR, "recomp", "_resolved_spidey_launcher.toml")
with open(tmp_toml, "w", encoding="utf-8") as f:
    f.write(txt)

try:
    for old_f in glob.glob(os.path.join(RECOMP_DIR, "funcs_*.c")):
        os.remove(old_f)

    res = subprocess.run([N64RECOMP, tmp_toml], capture_output=True, text=True)
    print("N64Recomp rc:", res.returncode)
    if res.stdout:
        print("STDOUT:", res.stdout[-600:])
    if res.stderr:
        print("STDERR:", res.stderr[-600:])
    if res.returncode != 0:
        raise SystemExit(res.returncode)
finally:
    if os.path.exists(tmp_toml):
        os.remove(tmp_toml)

# 1) Fix .rodata words decoded as assignment to $zero (0 = ...;)
# 2) Wire Spider-Man's 3 switch-table stubs directly into spidey_mips_exec
#    (critical for Level 1/2 world geometry, triggers, and entity spawners!).
MIPS_EXEC_STUBS = {
    "FUN_80088a00": 0x80088A00,
    "FUN_800a4420": 0x800A4420,
    "FUN_800a675c": 0x800A675C,
}
wired = set()
for p in sorted(glob.glob(os.path.join(RECOMP_DIR, "funcs_*.c"))):
    with open(p, "r", encoding="utf-8") as f:
        s = f.read()
    new_s = (
        s.replace("    0 = S32(0X0 << 16);", "    (void)S32(0X0 << 16);")
         .replace("    0 = do_ldl(rdram, 0, 0, 0X0);", "    (void)do_ldl(rdram, 0, 0, 0X0);")
    )
    for fn, addr in MIPS_EXEC_STUBS.items():
        stub_body = (
            f"RECOMP_FUNC void {fn}(uint8_t* rdram, recomp_context* ctx) {{\n"
            f"    uint64_t hi = 0, lo = 0, result = 0;\n"
            f"    int c1cs = 0;\n"
            f";}}"
        )
        stub_body_crlf = stub_body.replace("\n", "\r\n")
        rep_body = (
            f"RECOMP_FUNC void {fn}(uint8_t* rdram, recomp_context* ctx) {{\n"
            f"    spidey_mips_exec(rdram, ctx, 0x{addr:08X}u);\n"
            f"}}"
        )
        if stub_body in new_s:
            new_s = new_s.replace(stub_body, rep_body, 1)
            wired.add(fn)
            print(f"Wired {fn} -> spidey_mips_exec(0x{addr:08X}) in {os.path.basename(p)}")
        elif stub_body_crlf in new_s:
            new_s = new_s.replace(stub_body_crlf, rep_body, 1)
            wired.add(fn)
            print(f"Wired {fn} -> spidey_mips_exec(0x{addr:08X}) in {os.path.basename(p)}")
    if new_s != s:
        with open(p, "w", encoding="utf-8") as f:
            f.write(new_s)
        print(f"Updated {os.path.basename(p)}")

missing = set(MIPS_EXEC_STUBS.keys()) - wired
if missing:
    raise RuntimeError(f"Failed to wire required spidey_mips_exec stubs: {sorted(missing)}")

# Ensure extern "C" declarations for spidey hooks & overrides exist in funcs.h
fh_path = os.path.join(RECOMP_DIR, "funcs.h")
with open(fh_path, "r", encoding="utf-8") as f:
    fh = f.read()

decls = """
extern int g_in_native_tex_load;
void spidey_mips_exec(uint8_t* rdram, recomp_context* ctx, uint32_t addr);
void spidey_log_hex(const char* tag, uint32_t val);
void spidey_dump_decompressed_code(uint8_t* rdram, recomp_context* ctx);
void spidey_hook_cgame_run(uint8_t* rdram, recomp_context* ctx);
void spidey_hook_cgame_update(uint8_t* rdram, recomp_context* ctx);
void spidey_hook_level_lookup(uint8_t* rdram, recomp_context* ctx);
void spidey_hook_memset(uint8_t* rdram, recomp_context* ctx);
void spidey_submit_gfx_task(uint8_t* rdram, recomp_context* ctx);
void spidey_submit_audio_task(uint8_t* rdram, recomp_context* ctx);
void spidey_hook_pkr_open(uint8_t* rdram, recomp_context* ctx);
void spidey_hook_pkr_stream_open(uint8_t* rdram, recomp_context* ctx);
void spidey_hook_pkr_chunk(uint8_t* rdram, recomp_context* ctx);
void spidey_hook_pkr_read_sync(uint8_t* rdram, recomp_context* ctx);
void spidey_hook_pi_read(uint8_t* rdram, recomp_context* ctx);
void spidey_hook_pi_async_read(uint8_t* rdram, recomp_context* ctx);
void spidey_hook_tex_load(uint8_t* rdram, recomp_context* ctx);
void spidey_subtitles_on_sound_start_begin(uint32_t sound_id);
void spidey_subtitles_on_sound_start_end(uint32_t handle);
void spidey_subtitles_on_handle_stop(uint32_t handle);
void spidey_subtitles_clear(void);
void FUN_80024ad4(uint8_t* rdram, recomp_context* ctx);
void FUN_80024adc(uint8_t* rdram, recomp_context* ctx);
void FUN_80024ae4(uint8_t* rdram, recomp_context* ctx);
void FUN_80024aec(uint8_t* rdram, recomp_context* ctx);
void FUN_800d9f3c(uint8_t* rdram, recomp_context* ctx);
void osContStartQuery_recomp(uint8_t* rdram, recomp_context* ctx);
void osContGetQuery_recomp(uint8_t* rdram, recomp_context* ctx);
void osContInit_recomp(uint8_t* rdram, recomp_context* ctx);
void osContStartReadData_recomp(uint8_t* rdram, recomp_context* ctx);
void osContGetReadData_recomp(uint8_t* rdram, recomp_context* ctx);
void osPfsInitPak_recomp(uint8_t* rdram, recomp_context* ctx);
void osMotorInit_recomp(uint8_t* rdram, recomp_context* ctx);
"""
anchor = '#ifdef __cplusplus\nextern "C" {\n#endif\n'
if anchor not in fh:
    anchor = '#ifdef __cplusplus\r\nextern "C" {\r\n#endif\r\n'
if "g_in_native_tex_load" not in fh:
    fh = fh.replace(anchor, anchor + decls, 1)
    with open(fh_path, "w", encoding="utf-8") as f:
        f.write(fh)
    print("Injected spidey hook declarations into funcs.h")
