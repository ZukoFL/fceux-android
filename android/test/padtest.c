/* Small test program for the Android build: shows the buttons held on pad 1,
   counts frames, and beeps while A is held. Build with:
       cl65 -t nes -O -o padtest.nes padtest.c                                */
#include <nes.h>
#include <conio.h>
#include <joystick.h>

#define PAD1 (*(volatile unsigned char*)0x4016)

static const char *const names[8] = { "A", "B", "SELECT", "START", "UP", "DOWN", "LEFT", "RIGHT" };

static unsigned char readPad(void)
{
    unsigned char i, v = 0;
    PAD1 = 1;
    PAD1 = 0;
    for (i = 0; i < 8; ++i) {
        v >>= 1;
        if (PAD1 & 1) { v |= 0x80; }
    }
    return v;
}

void main(void)
{
    unsigned char pad, i;
    unsigned int frames = 0;
    clrscr();
    cputsxy(8, 3, "FCEUX PAD TEST");
    for (i = 0; i < 8; ++i) { cputsxy(8, 7 + i * 2, names[i]); }
    APU.status = 0x01;
    for (;;) {
        waitvsync();
        pad = readPad();
        for (i = 0; i < 8; ++i) { cputcxy(18, 7 + i * 2, (pad & (1 << i)) ? '*' : '.'); }
        gotoxy(8, 25);
        cprintf("FRAME %5u", ++frames);
        APU.pulse[0].control = (pad & 1) ? 0xBF : 0xB0;
        APU.pulse[0].period_low = 0xFD;
        APU.pulse[0].len_period_high = 0x00;
    }
}
