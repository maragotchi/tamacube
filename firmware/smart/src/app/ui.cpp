#pragma GCC optimize("O2")  // the rest of the firmware is built for size
#include "ui.h"

#include "screen.h"
#ifdef TAMA_BOARD_LCD154
#include <board_ui_fonts_lcd154.h>
#else
#include "../ui/ui_fonts.h"
#endif
#include <board_ui_code.h>
