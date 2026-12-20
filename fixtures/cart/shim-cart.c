/* Shim-boot cart fixture (project-authored).

   A minimal pinned-cc65 Lynx program whose main writes the post-boot marker
   $A5 to $8001 and then spins forever. The cartridge is built by the pinned
   cl65 and booted through the project-authored 512-byte shim; reaching main
   proves the shim, the stage-1 substitute, stage 2, the directory and the
   cc65 runtime all ran. It carries no startup vector and no boot-ROM path:
   the shim supplies the entry at $FE00. */
void main(void)
{
    *(volatile unsigned char *)0x8001 = 0xA5; /* post-boot marker */
    for (;;) {
    }
}
