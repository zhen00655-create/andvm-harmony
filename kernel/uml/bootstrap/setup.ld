SECTIONS {
  .rodata.harmosail_initramfs : ALIGN(8) {
    __initramfs_start = .;
    KEEP(*(.init.ramfs))
  }
  .data.harmosail_setup : ALIGN(8) {
    __uml_setup_start = .;
    KEEP(*(.uml.setup.init.uml_root_setup))
    KEEP(*(.uml.setup.init.uml_console_setup))
    KEEP(*(.uml.setup.init.uml_mem_setup))
    __uml_setup_end = .;
  }
}
