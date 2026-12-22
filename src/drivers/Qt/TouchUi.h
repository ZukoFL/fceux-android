/* FCE Ultra - NES/Famicom Emulator
 *
 * Touch screen front end additions (Android).
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */
// TouchUi.h
//
// Everything the Qt GUI needs to be usable with fingers on a small screen:
//   * an on-screen NES pad and a row of quick action buttons next to the video
//   * an on-screen PC keyboard, so every hotkey and hex/debugger key works
//   * title bars, scrolling and automatic fitting for the tool windows
// Compiled in when FCEUX_TOUCH_UI is defined. Always on for Android, and can be
// enabled on desktop (-DFCEUX_TOUCH_UI=ON) to work on it without a phone.
#pragma once

#ifdef FCEUX_TOUCH_UI

#include <stdint.h>

class QApplication;
class QMenu;
class QWidget;
class consoleWin_t;

namespace TouchUi
{
	// Must be the first thing that runs.
	void setupEnvironment(void);

	// Must run after the settings are ready and before the QApplication is created.
	void preInit(void);

	// Must run after the QApplication is created.
	void init(QApplication *app);

	// Places the video viewport into a container that also has the touch controls.
	QWidget *createConsoleArea(consoleWin_t *win, QWidget *viewport);

	// Adds the "Touch Screen" sub menu to the options menu.
	void addMenu(consoleWin_t *win, QMenu *optMenu);

	// Pad 1 buttons held on the screen: A, B, Select, Start, Up, Down, Left, Right.
	uint32_t padState(bool autoFireA, bool autoFireB);
}

#endif // FCEUX_TOUCH_UI
