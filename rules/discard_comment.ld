/* The ELF links' only linker script (rules/linux.txt, rules/android.txt): no .comment, the section that names the
   compiler's and the linker's commits. INSERT keeps ld.lld's own layout, so every other section stays as it was. */
SECTIONS { /DISCARD/ : { *(.comment) } } INSERT AFTER .text;
