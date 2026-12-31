/* extra linker script (tools/build.py adds it with -Wl,-T for the breadboard test unit): the Meets core's hot code (MEETS_IRAM) goes into a section of its own at the
   END of internal instruction RAM, so the IDF's interrupt vector code (reached by 128 KB jumps) stays near the vectors. As firmware/smart/hot.ld */
SECTIONS
{
  .iram_hot : ALIGN(4)
  {
    *(.iram_hot .iram_hot.*)
  } > iram0_0_seg
}
INSERT BEFORE .iram0.text_end;
