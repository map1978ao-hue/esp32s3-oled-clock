from pathlib import Path
import re

p = Path("esp-idf/components/bootloader_support/bootloader_flash/src/bootloader_flash.c")
if not p.is_file():
    raise SystemExit(f"ERROR: ESP-IDF source file not found: {p}")

s = p.read_text()
marker = "static IRAM_ATTR bool is_xmc_chip_strict"
start = s.find(marker)
if start < 0:
    raise SystemExit("ERROR: is_xmc_chip_strict() was not found in ESP-IDF v5.5.5.")

end = s.find("\n}", start)
if end < 0:
    raise SystemExit("ERROR: Could not locate the end of is_xmc_chip_strict().")
end += 2
func = s[start:end]

patch = "mfid == 0x70 && cpid == 0x18"
if patch in func:
    print("Patch already present.")
else:
    pattern = re.compile(
        r'(if\s*\(\s*vendor_id\s*!=\s*XMC_VENDOR_ID_1\s*\)\s*\{\s*return\s+false\s*;\s*\})'
    )
    replacement = r'''\1

    // Experimental exception for this board's XMC JEDEC ID 0x207018.
    if (mfid == 0x70 && cpid == 0x18) {
        return true;
    }'''
    patched, count = pattern.subn(replacement, func, count=1)
    if count != 1:
        raise SystemExit("ERROR: Expected XMC vendor check was not found; source was not modified.")
    s = s[:start] + patched + s[end:]
    p.write_text(s)
    print("Experimental XMC exception inserted.")

verify = p.read_text()
vstart = verify.find(marker)
vend = verify.find("\n}", vstart)
vfunc = verify[vstart:vend + 2] if vstart >= 0 and vend >= 0 else ""
if patch not in vfunc:
    raise SystemExit("ERROR: XMC patch verification failed.")
print("SUCCESS: XMC JEDEC ID 0x207018 patch verified.")
