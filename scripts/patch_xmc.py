from pathlib import Path

p = Path("esp-idf/components/bootloader_support/bootloader_flash/src/bootloader_flash.c")
s = p.read_text()

anchor = "    uint32_t cpid = BYTESHIFT(rdid, 0);"
exception = anchor + """

    // Experimental exception for this board's XMC JEDEC ID 0x207018.
    if (mfid == 0x70 && cpid == 0x18) {
        return true;
    }
"""
if "mfid == 0x70 && cpid == 0x18" not in s:
    if anchor not in s:
        raise SystemExit("ERROR: XMC cpid declaration not found in ESP-IDF v5.5.5 source.")
    s = s.replace(anchor, exception, 1)
    p.write_text(s)

if "mfid == 0x70 && cpid == 0x18" not in p.read_text():
    raise SystemExit("ERROR: XMC exception patch verification failed.")
print("Experimental XMC exception verified for JEDEC ID 0x207018.")
