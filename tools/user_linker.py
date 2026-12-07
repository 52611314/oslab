"""Derive page-aligned ELF segments from the course linker script."""
import pathlib

source = pathlib.Path("user/user.ld").read_text()
changes = {
    "SECTIONS": """PHDRS
{
  text PT_LOAD FLAGS(5);
  rodata PT_LOAD FLAGS(4);
  data PT_LOAD FLAGS(6);
}

SECTIONS""",
    "  .text : { *(.text .text.*) }": "  .text : { *(.text .text.*) } :text",
    "  .rodata : { *(.rodata .rodata.*) }":
        "  . = ALIGN(4096);\n  .rodata : { *(.rodata .rodata.*) *(.srodata*) } :rodata",
    "  .data : { *(.data .data.*) }":
        "  . = ALIGN(4096);\n  .data : { *(.data .data.*) *(.sdata*) } :data",
    "  .bss : {": "  . = ALIGN(8);\n  .bss : {",
    "  }\n\n  end = .;": "  } :data\n\n  end = .;",
}
for old, new in changes.items():
    if source.count(old) != 1:
        raise SystemExit("unexpected course user.ld")
    source = source.replace(old, new)
print("/* Generated from the course user/user.ld. */\n" + source)
