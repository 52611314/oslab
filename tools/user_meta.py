"""Derive a page-separated linker script; keep ELF metadata outside table ABI."""
import pathlib
import struct
import sys
if sys.argv[1:] == ["--linker"]:
    source = pathlib.Path("user/user.ld").read_text()
    changes = {
        "  .text : { *(.text .text.*) }":
        "  .text : { *(.text .text.*) }\n  lab3_text_end = .;",
        "  .rodata : { *(.rodata .rodata.*) }":
        "  . = ALIGN(4096);\n  lab3_ro_start = .;\n"
        "  .rodata : { *(.rodata .rodata.*) *(.srodata*) }\n  lab3_ro_end = .;",
        "  .data : { *(.data .data.*) }":
        "  . = ALIGN(4096);\n  lab3_rw_start = .;\n"
        "  .data : { *(.data .data.*) *(.sdata*) }\n  lab3_data_end = .;",
        "  .bss : {": "  . = ALIGN(8);\n  lab3_bss_start = .;\n  .bss : {",
    }
    for old, new in changes.items():
        if source.count(old) != 1:
            raise SystemExit("unexpected course user.ld; inspect before deriving")
        source = source.replace(old, new)
    print("/* Generated from unmodified user/user.ld for Lab3. */\n" + source)
    raise SystemExit(0)

print("/* Generated from ELF symbols, including BSS. */")
print("struct usermeta { const char *name; uint64 entry, text_end, ro_start, "
      "ro_end, rw_start, data_end, bss_start, memsize; };")
print("static const struct usermeta user_meta[] = {")
for name in sys.argv[1:]:
    data = pathlib.Path(f"user-flat/{name}.elf").read_bytes()
    hdr = struct.unpack_from("<16sHHIQQQIHHHHHH", data)
    if hdr[0][:6] != b"\x7fELF\x02\x01" or hdr[2] != 243:
        raise SystemExit(f"not a little-endian RISC-V ELF64: {name}")
    entry, shoff, shsize, shcount = hdr[4], hdr[6], hdr[11], hdr[12]
    sections = [struct.unpack_from("<IIQQQQIIQQ", data, shoff + i * shsize)
                for i in range(shcount)]
    symbols = {}
    for section in sections:
        if section[1] != 2:  # SHT_SYMTAB
            continue
        strings = sections[section[6]]
        strings = data[strings[4]:strings[4] + strings[5]]
        for off in range(section[4], section[4] + section[5], section[9]):
            sym = struct.unpack_from("<IBBHQQ", data, off)
            key = strings[sym[0]:].split(b"\0", 1)[0].decode()
            symbols[key] = sym[4]
    fields = [symbols[k] for k in ("lab3_text_end", "lab3_ro_start",
              "lab3_ro_end", "lab3_rw_start", "lab3_data_end",
              "lab3_bss_start", "end")]
    te, rs, re, rw, de, bs, end = fields
    if not (0 <= entry < te <= rs <= re <= rw <= de <= bs <= end):
        raise SystemExit(f"invalid user segment boundaries: {name}")
    if rs % 4096 or rw % 4096 or min(s[3] for s in sections if s[2] & 2) != 0:
        raise SystemExit(f"user image must start at VA 0 with separate pages: {name}")
    for s in sections:
        if s[2] & 2 and s[5]:
            if s[3] + s[5] > end:
                raise SystemExit(f"uncovered ELF section: {name}")
            if s[2] & 1 and s[3] < rw:
                raise SystemExit(f"writable section overlaps read-only pages: {name}")
    print('  {"' + name + '", ' + ', '.join(f"0x{x:x}UL" for x in [entry] + fields) + '},')
print("};")
