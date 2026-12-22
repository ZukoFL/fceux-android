/* FCE Ultra - NES/Famicom Emulator
 *
 * Touch screen front end additions (Android).
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */
// TouchUi.cpp
//
#ifdef FCEUX_TOUCH_UI

#include <atomic>
#include <cmath>
#include <functional>
#include <map>
#include <vector>

#include <QAbstractItemView>
#include <QActionGroup>
#include <QApplication>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLocale>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QProgressDialog>
#include <QScreen>
#include <QScrollArea>
#include <QScroller>
#include <QSettings>
#include <QTimer>
#include <QTouchEvent>
#include <QVBoxLayout>

#ifdef __ANDROID__
#include <android/log.h>
#include <pthread.h>
#include <unistd.h>
#endif

#include "Qt/TouchUi.h"
#include "Qt/ConsoleWindow.h"
#include "Qt/config.h"
#include "Qt/nes_shm.h"
#include "Qt/fceuWrapper.h"
#include "../../fceu.h"
#include "../../cart.h"
#include "../../file.h"
#include "../../state.h"

extern bool turbo;
extern bool AutoResumePlay;
extern CartInfo *currCartInfo;
void SilenceSound(int n);

// Runs a key through the shortcuts. Exported by QtGui for QtTest.
QT_BEGIN_NAMESPACE
Q_GUI_EXPORT bool qt_sendShortcutOverrideEvent(QObject *o, ulong timestamp, int k,
	Qt::KeyboardModifiers mods, const QString &text = QString(), bool autorep = false, ushort count = 1);
QT_END_NAMESPACE

namespace
{

const QColor BG_COLOR(24, 24, 27);
const QColor KEY_COLOR(58, 58, 64);
const QColor KEY_DOWN_COLOR(120, 120, 132);
const QColor TEXT_COLOR(232, 232, 236);
const QColor ACCENT_COLOR(196, 40, 48);
const QColor ACCENT_DOWN_COLOR(255, 96, 100);
const QColor TITLE_COLOR(44, 62, 92);

const char *SCALE_KEY    = "Touch/UiScalePercent";
const char *PAD_KEY      = "Touch/PadVisible";
const int   DEFAULT_SCALE = 80;

std::atomic<uint32_t> s_padBits{0};

enum PadBit
{
	PAD_A      = 0x001,
	PAD_B      = 0x002,
	PAD_SELECT = 0x004,
	PAD_START  = 0x008,
	PAD_UP     = 0x010,
	PAD_DOWN   = 0x020,
	PAD_LEFT   = 0x040,
	PAD_RIGHT  = 0x080,
	PAD_FIRE_A = 0x100,
	PAD_FIRE_B = 0x200
};

bool isUkrainian(void)
{
	return QLocale::system().language() == QLocale::Ukrainian;
}

QString pickText(const char *en, const char *uk)
{
	return QString::fromUtf8(isUkrainian() ? uk : en);
}

//----------------------------------------------------------------------------
// Shared by the pad and the keyboard: delivers touches, or the mouse when there
// is no touch screen, as numbered points that go down, move and go up.
//----------------------------------------------------------------------------
class TouchSurface : public QWidget
{
	public:
		TouchSurface(QWidget *parent) : QWidget(parent)
		{
			setAttribute(Qt::WA_AcceptTouchEvents);
			setAttribute(Qt::WA_OpaquePaintEvent);
			setFocusPolicy(Qt::NoFocus);
		}

	protected:
		virtual void pointDown(int id, const QPointF &pos) = 0;
		virtual void pointMove(int id, const QPointF &pos) = 0;
		virtual void pointUp(int id, const QPointF &pos) = 0;
		virtual void pointsCancelled(void) = 0;

		bool event(QEvent *event) override
		{
			switch (event->type())
			{
				case QEvent::TouchBegin:
				case QEvent::TouchUpdate:
				case QEvent::TouchEnd:
				{
					QTouchEvent *te = static_cast<QTouchEvent*>(event);

					for (const QEventPoint &p : te->points())
					{
						switch (p.state())
						{
							case QEventPoint::Pressed:  pointDown(p.id(), p.position()); break;
							case QEventPoint::Updated:  pointMove(p.id(), p.position()); break;
							case QEventPoint::Released: pointUp(p.id(), p.position());   break;
							default: break;
						}
					}
					event->accept();
					return true;
				}
				case QEvent::TouchCancel:
				case QEvent::Hide:
				case QEvent::WindowDeactivate:
					pointsCancelled();
				break;
				default:
				break;
			}
			return QWidget::event(event);
		}
		void mousePressEvent(QMouseEvent *event) override
		{
			if (event->button() == Qt::LeftButton)
			{
				pointDown(-1, event->position());
			}
			event->accept();
		}
		void mouseDoubleClickEvent(QMouseEvent *event) override { mousePressEvent(event); }
		void mouseMoveEvent(QMouseEvent *event) override
		{
			if (event->buttons() & Qt::LeftButton)
			{
				pointMove(-1, event->position());
			}
			event->accept();
		}
		void mouseReleaseEvent(QMouseEvent *event) override
		{
			if (event->button() == Qt::LeftButton)
			{
				pointUp(-1, event->position());
			}
			event->accept();
		}
		// Long presses arrive as right clicks, which mean nothing here
		void contextMenuEvent(QContextMenuEvent *event) override { event->accept(); }
};

//----------------------------------------------------------------------------
// On-screen PC keyboard. Keys go to whatever has the focus in its window.
//----------------------------------------------------------------------------
class TouchKeyboard : public TouchSurface
{
	public:
		TouchKeyboard(QWidget *parent) : TouchSurface(parent)
		{
			setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
			repeatTimer.setParent(this);
			QObject::connect(&repeatTimer, &QTimer::timeout, this, [this]() { repeatKey(); });
			buildKeys();
		}

		QSize sizeHint(void) const override { return QSize(320, 6 * 34); }
		QSize minimumSizeHint(void) const override { return QSize(200, 6 * 26); }

	protected:
		struct Key
		{
			QString label;
			QString shifted;   // empty: same key without text
			int     code;
			int     shiftCode;
			float   width;
			QRectF  rect;
		};
		enum { KEY_FN = -1 };

		void buildKeys(void)
		{
			auto k = [](const char *l, int code, float w = 1.0f)
			{
				return Key{ QString::fromUtf8(l), QString(), code, code, w, QRectF() };
			};
			auto t = [](const char *l, const char *s, int code, int shiftCode)
			{
				return Key{ QString::fromUtf8(l), QString::fromUtf8(s), code, shiftCode, 1.0f, QRectF() };
			};
			auto letters = [&t](const char *s)
			{
				std::vector<Key> row;
				for (; *s; s++)
				{
					const char lower[2] = { (char)(*s + 32), 0 };
					const char upper[2] = { *s, 0 };
					row.push_back(t(lower, upper, *s, *s));
				}
				return row;
			};
			rows.clear();
			rows.push_back({ k("Esc", Qt::Key_Escape), k("Tab", Qt::Key_Tab), k("Ctrl", Qt::Key_Control),
				k("Shift", Qt::Key_Shift), k("Alt", Qt::Key_Alt), k("Fn", KEY_FN),
				k("Home", Qt::Key_Home), k("End", Qt::Key_End), k("PgUp", Qt::Key_PageUp), k("PgDn", Qt::Key_PageDown) });
			if (fnActive)
			{
				rows.push_back({ k("F1", Qt::Key_F1), k("F2", Qt::Key_F2), k("F3", Qt::Key_F3), k("F4", Qt::Key_F4),
					k("F5", Qt::Key_F5), k("F6", Qt::Key_F6), k("F7", Qt::Key_F7), k("F8", Qt::Key_F8),
					k("F9", Qt::Key_F9), k("F10", Qt::Key_F10) });
				rows.push_back({ k("F11", Qt::Key_F11), k("F12", Qt::Key_F12), k("Ins", Qt::Key_Insert),
					k("Pause", Qt::Key_Pause), t("`", "~", Qt::Key_QuoteLeft, Qt::Key_AsciiTilde),
					t("[", "{", Qt::Key_BracketLeft, Qt::Key_BraceLeft), t("]", "}", Qt::Key_BracketRight, Qt::Key_BraceRight),
					t("\\", "|", Qt::Key_Backslash, Qt::Key_Bar) });
			}
			else
			{
				rows.push_back({ t("1", "!", Qt::Key_1, Qt::Key_Exclam), t("2", "@", Qt::Key_2, Qt::Key_At),
					t("3", "#", Qt::Key_3, Qt::Key_NumberSign), t("4", "$", Qt::Key_4, Qt::Key_Dollar),
					t("5", "%", Qt::Key_5, Qt::Key_Percent), t("6", "^", Qt::Key_6, Qt::Key_AsciiCircum),
					t("7", "&", Qt::Key_7, Qt::Key_Ampersand), t("8", "*", Qt::Key_8, Qt::Key_Asterisk),
					t("9", "(", Qt::Key_9, Qt::Key_ParenLeft), t("0", ")", Qt::Key_0, Qt::Key_ParenRight) });
				rows.push_back(letters("QWERTYUIOP"));
			}
			std::vector<Key> row = letters("ASDFGHJKL");
			row.push_back(k("Bksp", Qt::Key_Backspace));
			rows.push_back(row);
			row = letters("ZXCVBNM");
			row.push_back(t(",", "<", Qt::Key_Comma, Qt::Key_Less));
			row.push_back(t(".", ">", Qt::Key_Period, Qt::Key_Greater));
			row.push_back(t("/", "?", Qt::Key_Slash, Qt::Key_Question));
			rows.push_back(row);
			rows.push_back({ t("-", "_", Qt::Key_Minus, Qt::Key_Underscore), t("=", "+", Qt::Key_Equal, Qt::Key_Plus),
				t(";", ":", Qt::Key_Semicolon, Qt::Key_Colon), k("Space", Qt::Key_Space, 1.6f),
				k("Del", Qt::Key_Delete), k("Enter", Qt::Key_Return, 1.4f),
				k("\xE2\x86\x90", Qt::Key_Left), k("\xE2\x86\x91", Qt::Key_Up),
				k("\xE2\x86\x93", Qt::Key_Down), k("\xE2\x86\x92", Qt::Key_Right) });
			layoutKeys();
		}

		void layoutKeys(void)
		{
			const qreal rowH = (qreal)height() / rows.size();
			qreal y = 0;

			for (auto &row : rows)
			{
				float total = 0;
				for (const Key &key : row) { total += key.width; }
				qreal x = 0;
				for (Key &key : row)
				{
					const qreal w = width() * key.width / total;
					key.rect = QRectF(x, y, w, rowH);
					x += w;
				}
				y += rowH;
			}
			update();
		}

		void resizeEvent(QResizeEvent *) override { layoutKeys(); }

		static Qt::KeyboardModifier modifierOf(int code)
		{
			switch (code)
			{
				case Qt::Key_Control: return Qt::ControlModifier;
				case Qt::Key_Shift:   return Qt::ShiftModifier;
				case Qt::Key_Alt:     return Qt::AltModifier;
				default:              return Qt::NoModifier;
			}
		}

		void paintEvent(QPaintEvent *) override
		{
			QPainter p(this);
			p.fillRect(rect(), BG_COLOR);
			p.setRenderHint(QPainter::Antialiasing);
			const bool shift = mods & Qt::ShiftModifier;

			for (const auto &row : rows)
			{
				for (const Key &key : row)
				{
					bool down = (key.code == KEY_FN) ? fnActive : (bool)(mods & modifierOf(key.code));

					for (const auto &h : held) { down = down || (h.second.code == key.code); }

					p.setPen(Qt::NoPen);
					p.setBrush(down ? KEY_DOWN_COLOR : KEY_COLOR);
					p.drawRoundedRect(key.rect.adjusted(1.5, 1.5, -1.5, -1.5), 4, 4);

					QString label = (shift && !key.shifted.isEmpty()) ? key.shifted : key.label;
					QFont f = font();
					int px = (int)(key.rect.height() * 0.45);
					f.setPixelSize(qBound(8, px, 22));
					while ((f.pixelSize() > 8) && (QFontMetrics(f).horizontalAdvance(label) > key.rect.width() - 5))
					{
						f.setPixelSize(f.pixelSize() - 1);
					}
					p.setFont(f);
					p.setPen(TEXT_COLOR);
					p.drawText(key.rect, Qt::AlignCenter, label);
				}
			}
		}

		const Key *keyAt(const QPointF &pos) const
		{
			for (const auto &row : rows)
			{
				for (const Key &key : row)
				{
					if (key.rect.contains(pos)) { return &key; }
				}
			}
			return nullptr;
		}

		QWidget *target(void) const
		{
			if (QWidget *popup = QApplication::activePopupWidget()) { return popup; }
			QWidget *w = window()->focusWidget();
			return w ? w : window();
		}

		void send(QEvent::Type type, int code, const QString &text, bool repeat = false)
		{
			QPointer<QWidget> w = target();

			if (type == QEvent::KeyPress)
			{
				if (qt_sendShortcutOverrideEvent(w, 0, code, mods, text, repeat))
				{
					return;
				}
				if (!w) { return; }
			}
			QKeyEvent ev(type, code, mods, text, repeat);
			QApplication::sendEvent(w, &ev);
		}

		void pointDown(int id, const QPointF &pos) override
		{
			const Key *key = keyAt(pos);

			if (key == nullptr) { return; }

			if (key->code == KEY_FN)
			{
				fnActive = !fnActive;
				buildKeys();
				return;
			}
			const Qt::KeyboardModifier mod = modifierOf(key->code);

			if (mod != Qt::NoModifier)
			{	// Sticky: stays on until it has been used, or is tapped again
				const int code = key->code;
				const bool on = !(mods & mod);
				mods.setFlag(mod, on);
				send(on ? QEvent::KeyPress : QEvent::KeyRelease, code, QString());
				update();
				return;
			}
			Held h;
			const bool shift = mods & Qt::ShiftModifier;
			h.code = key->code;
			h.sent = shift ? key->shiftCode : key->code;
			if (!key->shifted.isEmpty() && !(mods & (Qt::ControlModifier | Qt::AltModifier)))
			{
				h.text = shift ? key->shifted : key->label;
			}
			else if (key->code == Qt::Key_Space)
			{
				h.text = QStringLiteral(" ");
			}
			held[id] = h;
			update();

			// Games and hotkeys want to know how long a key is held, text wants repeats
			if (qobject_cast<consoleWin_t*>(window()) == nullptr)
			{
				repeatTimer.start(450);
			}
			// May open a dialog and not return for a while
			send(QEvent::KeyPress, h.sent, h.text);
		}
		void pointMove(int, const QPointF &) override {}
		void pointUp(int id, const QPointF &) override
		{
			auto it = held.find(id);

			if (it == held.end()) { return; }

			const Held h = it->second;
			held.erase(it);
			repeatTimer.stop();
			send(QEvent::KeyRelease, h.sent, h.text);
			releaseModifiers();
			update();
		}
		void pointsCancelled(void) override
		{
			repeatTimer.stop();
			std::map<int, Held> old;
			old.swap(held);
			for (const auto &h : old)
			{
				send(QEvent::KeyRelease, h.second.sent, h.second.text);
			}
			releaseModifiers();
			update();
		}
		void releaseModifiers(void)
		{
			for (int code : { (int)Qt::Key_Control, (int)Qt::Key_Shift, (int)Qt::Key_Alt })
			{
				if (mods & modifierOf(code))
				{
					mods.setFlag(modifierOf(code), false);
					send(QEvent::KeyRelease, code, QString());
				}
			}
		}
		void repeatKey(void)
		{
			if (held.empty())
			{
				repeatTimer.stop();
				return;
			}
			repeatTimer.start(60);
			const Held h = held.rbegin()->second;
			send(QEvent::KeyPress, h.sent, h.text, true);
		}

	private:
		struct Held
		{
			int code = 0;
			int sent = 0;
			QString text;
		};
		std::vector<std::vector<Key>> rows;
		std::map<int, Held>  held;
		Qt::KeyboardModifiers mods = Qt::NoModifier;
		QTimer repeatTimer;
		bool fnActive = false;
};

//----------------------------------------------------------------------------
// Video in the middle or on top, touch controls around it.
//----------------------------------------------------------------------------
class TouchConsoleArea : public TouchSurface
{
	public:
		enum Tool
		{
			TOOL_MENU,
			TOOL_OPEN,
			TOOL_PAUSE,
			TOOL_TURBO,
			TOOL_SAVE,
			TOOL_LOAD,
			TOOL_KEYBOARD,
			TOOL_PAD,
			TOOL_FULLSCREEN,
			TOOL_COUNT
		};

		TouchConsoleArea(consoleWin_t *w, QWidget *view) : TouchSurface(w), win(w), viewport(view)
		{
			viewport->setParent(this);
			viewport->show();
			keyboard = new TouchKeyboard(this);
			keyboard->hide();
			padVisible = QSettings().value(PAD_KEY, true).toBool();
			setMinimumSize(200, 200);

			// The state shown on the buttons can also change from the menus
			QTimer *t = new QTimer(this);
			QObject::connect(t, &QTimer::timeout, this, [this]()
			{
				const bool paused = FCEUI_EmulationPaused() != 0;

				if ((paused != shownPaused) || (turbo != shownTurbo))
				{
					shownPaused = paused;
					shownTurbo  = turbo;
					update();
				}
			});
			t->start(250);
		}

		bool isPadVisible(void) const { return padVisible; }

		void setPadVisible(bool visible)
		{
			padVisible = visible;
			QSettings().setValue(PAD_KEY, visible);
			releaseAll();
			arrange();
		}

	protected:
		struct Round { QPointF c; qreal r = 0; };

		void resizeEvent(QResizeEvent *) override { arrange(); }

		// Width / height the video wants to have
		static qreal videoAspect(void)
		{
			int select = 0;
			bool force = false;
			g_config->getOption("SDL.ForceAspect", &force);
			g_config->getOption("SDL.AspectSelect", &select);

			switch (force ? select : 3)
			{
				case 1:  return 8.0 / 7.0;
				case 2:  return 11.0 / 8.0;
				case 3:  return 4.0 / 3.0;
				case 4:  return 16.0 / 9.0;
				default: return 256.0 / 240.0;
			}
		}

		void arrange(void)
		{
			const qreal aspect = videoAspect();
			const qreal W = width(), H = height();
			const bool keys = !keyboard->isHidden();

			landscape = W > H * 1.05;
			showPad   = padVisible && !(keys && !landscape);

			for (QRectF &r : toolRect) { r = QRectF(); }

			QRectF video, dpadZone, btnZone;

			if (landscape)
			{
				qreal kh = keys ? qMin(H * 0.5, 230.0) : 0;
				qreal vh = H - kh;
				qreal side = qBound(0.0, (W - vh * aspect) / 2, W * 0.32);
				const qreal minSide = padVisible ? qMin(150.0, W * 0.27) : 46.0;

				if (!padVisible) { side = minSide; } else { side = qMax(side, minSide); }

				video = QRectF(side, 0, W - 2 * side, vh);

				if (padVisible)
				{
					const qreal b = qMin(46.0, side / 5);
					for (int i = 0; i < 5; i++)          { toolRect[i] = QRectF(i * b, 0, b, b); }
					for (int i = 5; i < TOOL_COUNT; i++) { toolRect[i] = QRectF(W - (TOOL_COUNT - i) * b, 0, b, b); }
					dpadZone = QRectF(0, b, side, vh - b);
					btnZone  = QRectF(W - side, b, side, vh - b);
				}
				else
				{
					const qreal b = qMin(side, vh / 5);
					for (int i = 0; i < 5; i++)          { toolRect[i] = QRectF(0, i * b, side, b); }
					for (int i = 5; i < TOOL_COUNT; i++) { toolRect[i] = QRectF(W - side, (i - 5) * b, side, b); }
				}
				keyboard->setGeometry(QRectF(0, vh, W, kh).toRect());
			}
			else
			{
				const qreal strip = qMin(46.0, W / TOOL_COUNT);
				const qreal minPad = (padVisible || keys) ? qMin(210.0, H * 0.42) : 0;
				qreal vh = padVisible || keys ? qMin(W / aspect, H - strip - minPad) : H - strip;

				video = QRectF(0, 0, W, vh);
				for (int i = 0; i < TOOL_COUNT; i++)
				{
					toolRect[i] = QRectF(i * W / TOOL_COUNT, vh, W / TOOL_COUNT, strip);
				}
				const QRectF rest(0, vh + strip, W, H - vh - strip);
				if (keys)
				{
					const qreal kh = qMin(rest.height(), 330.0);
					keyboard->setGeometry(QRectF(0, H - kh, W, kh).toRect());
				}
				dpadZone = QRectF(0, rest.top(), W * 0.5, rest.height());
				btnZone  = QRectF(W * 0.5, rest.top(), W * 0.5, rest.height());
			}
			viewport->setGeometry(video.toRect());
			videoRect = video;

			if (showPad)
			{
				const qreal pill = qMin(34.0, dpadZone.height() * 0.13);
				QRectF dz = dpadZone.adjusted(6, 4, -6, -pill - 12);
				QRectF bz = btnZone.adjusted(6, 4, -6, -pill - 12);
				dpad.r = qMin(qMin(dz.width(), dz.height()) / 2, 115.0);
				dpad.c = dz.center();

				// Two big buttons with a rapid fire one above each
				const qreal r = qMin(qMin(bz.width() / 4.5, bz.height() / 4.6), 46.0);
				const QPointF c = bz.center() + QPointF(0, r * 0.7);
				btnB = { c + QPointF(-r * 1.12,  r * 0.42), r };
				btnA = { c + QPointF( r * 1.12, -r * 0.42), r };
				fireB = { btnB.c + QPointF(0, -r * 1.95), r * 0.68 };
				fireA = { btnA.c + QPointF(0, -r * 1.95), r * 0.68 };

				const qreal pw = qMin(dpadZone.width() * 0.5, 92.0);
				selectRect = QRectF(0, 0, pw, pill);
				startRect  = selectRect;
				if (landscape)
				{
					selectRect.moveCenter(QPointF(dpadZone.center().x(), dpadZone.bottom() - pill / 2 - 6));
					startRect.moveCenter(QPointF(btnZone.center().x(), btnZone.bottom() - pill / 2 - 6));
				}
				else
				{
					selectRect.moveCenter(QPointF(dpadZone.right() - pw / 2 - 8, dpadZone.bottom() - pill / 2 - 6));
					startRect.moveCenter(QPointF(btnZone.left() + pw / 2 + 8, btnZone.bottom() - pill / 2 - 6));
				}
			}
			update();
		}

		//--- input ----------------------------------------------------------
		struct Point { bool dpad = false; int tool = -1; uint32_t bits = 0; };

		static bool hit(const Round &b, const QPointF &p, qreal slack)
		{
			return std::hypot(p.x() - b.c.x(), p.y() - b.c.y()) <= b.r * slack;
		}

		uint32_t dpadBits(const QPointF &p) const
		{
			const qreal dx = p.x() - dpad.c.x(), dy = p.y() - dpad.c.y();

			if (std::hypot(dx, dy) < dpad.r * 0.18) { return 0; }

			// 8 sectors; straight directions get 54 degrees and diagonals 36
			const qreal limit = 0.51; // tan(27 deg)
			uint32_t bits = 0;
			if (std::fabs(dx) > std::fabs(dy) * limit) { bits |= (dx < 0) ? PAD_LEFT : PAD_RIGHT; }
			if (std::fabs(dy) > std::fabs(dx) * limit) { bits |= (dy < 0) ? PAD_UP   : PAD_DOWN;  }
			return bits;
		}

		uint32_t buttonBits(const QPointF &p) const
		{
			uint32_t bits = 0;

			if (hit(fireA, p, 1.15)) { return PAD_FIRE_A; }
			if (hit(fireB, p, 1.15)) { return PAD_FIRE_B; }
			// The areas overlap in between, to press both with one thumb
			if (hit(btnA, p, 1.3)) { bits |= PAD_A; }
			if (hit(btnB, p, 1.3)) { bits |= PAD_B; }
			if (bits == 0)
			{
				if (selectRect.adjusted(-6, -8, 6, 8).contains(p)) { bits |= PAD_SELECT; }
				if (startRect.adjusted(-6, -8, 6, 8).contains(p))  { bits |= PAD_START;  }
			}
			return bits;
		}

		void pointDown(int id, const QPointF &pos) override
		{
			Point pt;

			for (int i = 0; i < TOOL_COUNT; i++)
			{
				if (toolRect[i].contains(pos)) { pt.tool = i; }
			}
			if ((pt.tool < 0) && showPad)
			{
				pt.bits = buttonBits(pos);
				if ((pt.bits == 0) && hit(dpad, pos, 1.35))
				{
					pt.dpad = true;
					pt.bits = dpadBits(pos);
				}
			}
			points[id] = pt;
			publish();
		}
		void pointMove(int id, const QPointF &pos) override
		{
			auto it = points.find(id);

			if ((it == points.end()) || (it->second.tool >= 0) || !showPad) { return; }

			it->second.bits = it->second.dpad ? dpadBits(pos) : buttonBits(pos);
			publish();
		}
		void pointUp(int id, const QPointF &pos) override
		{
			auto it = points.find(id);

			if (it == points.end()) { return; }

			const int tool = it->second.tool;
			points.erase(it);
			publish();

			if ((tool >= 0) && toolRect[tool].contains(pos))
			{	// Not from inside the touch event: some of these run a dialog
				QTimer::singleShot(0, this, [this, tool]() { runTool(tool); });
			}
		}
		void pointsCancelled(void) override { releaseAll(); }

		void releaseAll(void)
		{
			points.clear();
			publish();
		}

		void publish(void)
		{
			uint32_t bits = 0;
			for (const auto &p : points) { bits |= p.second.bits; }
			s_padBits.store(bits, std::memory_order_relaxed);
			update();
		}

		void runTool(int tool)
		{
			switch (tool)
			{
				case TOOL_MENU:       win->toggleMenuVis(); break;
				case TOOL_OPEN:       win->openROMFile(); break;
				case TOOL_PAUSE:      QMetaObject::invokeMethod(win, "consolePause"); break;
				case TOOL_TURBO:      FCEUD_TurboToggle(); shownTurbo = turbo; break;
				case TOOL_SAVE:       QMetaObject::invokeMethod(win, "quickSave"); break;
				case TOOL_LOAD:       QMetaObject::invokeMethod(win, "quickLoad"); break;
				case TOOL_KEYBOARD:
					keyboard->setVisible(keyboard->isHidden());
					releaseAll();
					arrange();
				break;
				case TOOL_PAD:        setPadVisible(!padVisible); break;
				case TOOL_FULLSCREEN: win->toggleFullscreen(); break;
				default: break;
			}
			update();
		}

		//--- drawing --------------------------------------------------------
		void paintEvent(QPaintEvent *) override
		{
			QPainter p(this);
			const uint32_t bits = s_padBits.load(std::memory_order_relaxed);

			p.setClipRegion(QRegion(rect()) - QRegion(viewport->geometry()));
			p.fillRect(rect(), BG_COLOR);
			p.setRenderHint(QPainter::Antialiasing);

			for (int i = 0; i < TOOL_COUNT; i++) { drawTool(p, i); }

			if (!showPad) { return; }

			// D-pad
			const qreal r = dpad.r, a = r * 0.34;
			p.setPen(Qt::NoPen);
			p.setBrush(QColor(38, 38, 42));
			p.drawEllipse(dpad.c, r, r);
			QPainterPath cross;
			cross.setFillRule(Qt::WindingFill);
			cross.addRoundedRect(QRectF(dpad.c.x() - a, dpad.c.y() - r * 0.94, 2 * a, r * 1.88), 6, 6);
			cross.addRoundedRect(QRectF(dpad.c.x() - r * 0.94, dpad.c.y() - a, r * 1.88, 2 * a), 6, 6);
			p.setBrush(KEY_COLOR);
			p.drawPath(cross.simplified());

			const struct { uint32_t bit; qreal x, y; } arrows[] = {
				{ PAD_UP, 0, -1 }, { PAD_DOWN, 0, 1 }, { PAD_LEFT, -1, 0 }, { PAD_RIGHT, 1, 0 } };
			for (const auto &w : arrows)
			{
				const QPointF tip  = dpad.c + QPointF(w.x, w.y) * r * 0.84;
				const QPointF base = dpad.c + QPointF(w.x, w.y) * r * 0.52;
				const QPointF side = QPointF(-w.y, w.x) * r * 0.2;
				QPolygonF tri;
				tri << tip << base + side << base - side;
				p.setBrush((bits & w.bit) ? TEXT_COLOR : QColor(112, 112, 122));
				p.drawPolygon(tri);
			}
			drawRound(p, btnA,  "A", bits & PAD_A, false);
			drawRound(p, btnB,  "B", bits & PAD_B, false);
			drawRound(p, fireA, "A\xE2\x9A\xA1", bits & PAD_FIRE_A, true);
			drawRound(p, fireB, "B\xE2\x9A\xA1", bits & PAD_FIRE_B, true);
			drawPill(p, selectRect, "SELECT", bits & PAD_SELECT);
			drawPill(p, startRect,  "START",  bits & PAD_START);
		}

		void drawRound(QPainter &p, const Round &b, const char *text, bool down, bool rapid)
		{
			p.setPen(Qt::NoPen);
			p.setBrush(rapid ? (down ? KEY_DOWN_COLOR : KEY_COLOR) : (down ? ACCENT_DOWN_COLOR : ACCENT_COLOR));
			p.drawEllipse(b.c, b.r, b.r);
			QFont f = font();
			f.setBold(true);
			f.setPixelSize(qMax(9, (int)(b.r * (rapid ? 0.7 : 0.85))));
			p.setFont(f);
			p.setPen(Qt::white);
			const QRectF box(b.c.x() - b.r, b.c.y() - b.r, 2 * b.r, 2 * b.r);
			if (rapid)
			{	// Letter with a small lightning bolt, which not every font has
				p.drawText(box.adjusted(0, 0, -b.r * 0.55, 0), Qt::AlignCenter, QString(QLatin1Char(text[0])));
				QPolygonF bolt;
				for (const QPointF &q : { QPointF(.15,-.55), QPointF(-.25,.1), QPointF(.0,.1), QPointF(-.1,.55), QPointF(.3,-.12), QPointF(.05,-.12) })
				{
					bolt << b.c + QPointF(b.r * 0.38, 0) + q * b.r * 0.75;
				}
				p.setPen(Qt::NoPen);
				p.setBrush(QColor(255, 206, 64));
				p.drawPolygon(bolt);
			}
			else
			{
				p.drawText(box, Qt::AlignCenter, QLatin1String(text));
			}
		}

		void drawPill(QPainter &p, const QRectF &r, const char *text, bool down)
		{
			p.setPen(Qt::NoPen);
			p.setBrush(down ? KEY_DOWN_COLOR : KEY_COLOR);
			p.drawRoundedRect(r, r.height() / 2, r.height() / 2);
			QFont f = font();
			f.setBold(true);
			f.setPixelSize(qMax(8, (int)(r.height() * 0.42)));
			p.setFont(f);
			p.setPen(TEXT_COLOR);
			p.drawText(r, Qt::AlignCenter, QLatin1String(text));
		}

		void drawTool(QPainter &p, int tool)
		{
			const QRectF r = toolRect[tool];

			if (r.isEmpty()) { return; }

			bool down = false, on = false;
			for (const auto &pt : points) { down = down || (pt.second.tool == tool); }
			if (tool == TOOL_PAUSE)      { on = shownPaused; }
			if (tool == TOOL_TURBO)      { on = shownTurbo; }
			if (tool == TOOL_KEYBOARD)   { on = !keyboard->isHidden(); }
			if (tool == TOOL_PAD)        { on = padVisible; }

			p.save();
			if (down)
			{
				p.fillRect(r, KEY_COLOR);
			}
			const qreal s = qMin(r.width(), r.height()) * 0.56 / 24.0;
			p.translate(r.center());
			p.scale(s, s);
			p.translate(-12, -12);
			const QColor c = on ? QColor(255, 206, 64) : TEXT_COLOR;
			p.setPen(QPen(c, 2.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
			p.setBrush(Qt::NoBrush);

			switch (tool)
			{
				case TOOL_MENU:
					for (int y : { 6, 12, 18 }) { p.drawLine(3, y, 21, y); }
				break;
				case TOOL_OPEN:
					p.drawPolygon(QPolygonF() << QPointF(2, 20) << QPointF(2, 4) << QPointF(9, 4) << QPointF(11, 7)
						<< QPointF(21, 7) << QPointF(21, 20));
				break;
				case TOOL_PAUSE:
					p.setBrush(c);
					if (on)
					{
						p.drawPolygon(QPolygonF() << QPointF(6, 4) << QPointF(20, 12) << QPointF(6, 20));
					}
					else
					{
						p.drawRect(QRectF(6, 4, 3, 16));
						p.drawRect(QRectF(15, 4, 3, 16));
					}
				break;
				case TOOL_TURBO:
					p.setBrush(c);
					p.drawPolygon(QPolygonF() << QPointF(3, 5) << QPointF(11, 12) << QPointF(3, 19));
					p.drawPolygon(QPolygonF() << QPointF(13, 5) << QPointF(21, 12) << QPointF(13, 19));
				break;
				case TOOL_SAVE: // arrow into a tray
				case TOOL_LOAD: // arrow out of it
				{
					const bool save = (tool == TOOL_SAVE);
					p.drawPolyline(QPolygonF() << QPointF(3, 14) << QPointF(3, 21) << QPointF(21, 21) << QPointF(21, 14));
					p.drawLine(QPointF(12, 2), QPointF(12, 15));
					const qreal tip = save ? 15 : 2, back = save ? 10 : 7;
					p.drawPolyline(QPolygonF() << QPointF(7, back) << QPointF(12, tip) << QPointF(17, back));
				}
				break;
				case TOOL_KEYBOARD:
					p.drawRoundedRect(QRectF(1, 5, 22, 14), 2, 2);
					for (int x : { 6, 10, 14, 18 }) { p.drawPoint(x, 10); }
					p.drawLine(7, 15, 17, 15);
				break;
				case TOOL_PAD:
					p.drawRoundedRect(QRectF(1, 6, 22, 13), 5, 5);
					p.drawLine(QPointF(7.5, 9.8), QPointF(7.5, 15.2));
					p.drawLine(QPointF(4.8, 12.5), QPointF(10.2, 12.5));
					p.drawPoint(QPointF(15, 14));
					p.drawPoint(QPointF(19, 11));
				break;
				case TOOL_FULLSCREEN:
					p.drawPolyline(QPolygonF() << QPointF(3, 9) << QPointF(3, 3) << QPointF(9, 3));
					p.drawPolyline(QPolygonF() << QPointF(15, 3) << QPointF(21, 3) << QPointF(21, 9));
					p.drawPolyline(QPolygonF() << QPointF(21, 15) << QPointF(21, 21) << QPointF(15, 21));
					p.drawPolyline(QPolygonF() << QPointF(9, 21) << QPointF(3, 21) << QPointF(3, 15));
				break;
				default: break;
			}
			p.restore();
		}

	private:
		consoleWin_t  *win;
		QWidget       *viewport;
		TouchKeyboard *keyboard;
		bool padVisible  = true;
		bool showPad     = true;
		bool landscape   = false;
		bool shownPaused = false;
		bool shownTurbo  = false;
		QRectF videoRect;
		QRectF toolRect[TOOL_COUNT];
		QRectF selectRect, startRect;
		Round  dpad, btnA, btnB, fireA, fireB;
		std::map<int, Point> points;
};

//----------------------------------------------------------------------------
// Android has no window decorations, so tool windows bring their own title bar.
//----------------------------------------------------------------------------
class TouchTitleBar : public QWidget
{
	public:
		TouchTitleBar(QWidget *parent) : QWidget(parent)
		{
			setFixedHeight(34);
			setFocusPolicy(Qt::NoFocus);
			setAttribute(Qt::WA_OpaquePaintEvent);
		}
		std::function<void(void)> onKeyboard;
		std::function<void(void)> onMaximize;

		QSize sizeHint(void) const override { return QSize(160, 34); }

	protected:
		QRect button(int fromRight) const
		{
			const int w = 42;
			return QRect(width() - (fromRight + 1) * w, 0, w, height());
		}
		void paintEvent(QPaintEvent *) override
		{
			QPainter p(this);
			p.fillRect(rect(), TITLE_COLOR);
			QFont f = font();
			f.setBold(true);
			p.setFont(f);
			p.setPen(Qt::white);
			QString title = window()->windowTitle();
			title.remove(QStringLiteral("[*]"));
			const QRect r(10, 0, button(2).left() - 14, height());
			p.drawText(r, Qt::AlignVCenter | Qt::AlignLeft, fontMetrics().elidedText(title, Qt::ElideRight, r.width()));

			p.setRenderHint(QPainter::Antialiasing);
			p.setPen(QPen(Qt::white, 1.8, Qt::SolidLine, Qt::RoundCap));
			QPointF c = QRectF(button(0)).center();
			p.drawLine(c + QPointF(-6, -6), c + QPointF(6, 6));
			p.drawLine(c + QPointF(-6, 6), c + QPointF(6, -6));
			c = QRectF(button(1)).center();
			p.drawRect(QRectF(c.x() - 6, c.y() - 6, 12, 12));
			c = QRectF(button(2)).center();
			p.drawRoundedRect(QRectF(c.x() - 10, c.y() - 6, 20, 12), 2, 2);
			for (int x : { -5, 0, 5 }) { p.drawPoint(c + QPointF(x, -2)); }
			p.drawLine(c + QPointF(-5, 3), c + QPointF(5, 3));
		}
		void mousePressEvent(QMouseEvent *event) override
		{
			pressed = -1;
			for (int i = 0; i < 3; i++)
			{
				if (button(i).contains(event->pos())) { pressed = i; }
			}
			grab  = event->globalPosition().toPoint() - window()->pos();
			event->accept();
		}
		void mouseMoveEvent(QMouseEvent *event) override
		{
			if ((pressed < 0) && (event->buttons() & Qt::LeftButton))
			{
				QPoint pos = event->globalPosition().toPoint() - grab;
				const QRect avail = window()->screen()->availableGeometry();
				// Keep a part of the title bar within reach
				pos.setX(qBound(avail.left() - window()->width() + 130, pos.x(), avail.right() - 80));
				pos.setY(qBound(avail.top(), pos.y(), avail.bottom() - height()));
				window()->move(pos);
			}
			event->accept();
		}
		void mouseReleaseEvent(QMouseEvent *event) override
		{
			const int b = pressed;
			pressed = -1;
			event->accept();

			if ((b < 0) || !button(b).contains(event->pos())) { return; }

			if      (b == 0) { QPointer<QWidget> w = window(); QTimer::singleShot(0, w, [w]() { if (w) { w->close(); } }); }
			else if (b == 1) { if (onMaximize) { onMaximize(); } }
			else             { if (onKeyboard) { onKeyboard(); } }
		}
	private:
		int    pressed = -1;
		QPoint grab;
};

//----------------------------------------------------------------------------
class TouchManager : public QObject
{
	public:
		TouchManager(QApplication *app) : QObject(app)
		{
			app->installEventFilter(this);

			QObject::connect(app, &QGuiApplication::applicationStateChanged, this,
				[this](Qt::ApplicationState state) { stateChanged(state); });

			if (QScreen *scr = app->primaryScreen())
			{
				QObject::connect(scr, &QScreen::availableGeometryChanged, this, [this]() { refitAll(); });
				QObject::connect(scr, &QScreen::geometryChanged, this, [this]() { refitAll(); });
			}
		}

	protected:
		bool eventFilter(QObject *obj, QEvent *event) override
		{
			switch (event->type())
			{
				case QEvent::Show:
					if (QDialog *dlg = qobject_cast<QDialog*>(obj))
					{
						showDialog(dlg);
					}
					else if (QAbstractItemView *view = qobject_cast<QAbstractItemView*>(obj))
					{	// Lists scroll with a finger, like everywhere else on a phone
						if (!view->property("touchScroll").toBool())
						{
							view->setProperty("touchScroll", true);
							QScroller::grabGesture(view->viewport(), QScroller::TouchGesture);
						}
					}
				break;
				case QEvent::Close:
					// Dialogs save their size in closeEvent. That has to be the size of
					// the contents, or they would grow every time they are opened.
					if (wanted.contains(obj))
					{
						QDialog *dlg = static_cast<QDialog*>(obj);
						dlg->resize(wanted.value(dlg));
						QTimer::singleShot(0, dlg, [this, dlg]() { if (dlg->isVisible()) { fit(dlg); } });
					}
				break;
				case QEvent::MouseButtonPress:
				case QEvent::MouseButtonRelease:
				case QEvent::MouseMove:
				case QEvent::TouchBegin:
					if (QMenu *m = qobject_cast<QMenu*>(obj))
					{
						QPointF lp, gp;
						if (event->type() == QEvent::TouchBegin)
						{
							lp = static_cast<QTouchEvent*>(event)->points().first().position();
							gp = static_cast<QTouchEvent*>(event)->points().first().globalPosition();
						}
						else
						{
							lp = static_cast<QMouseEvent*>(event)->position();
							gp = static_cast<QMouseEvent*>(event)->globalPosition();
						}
						QAction *a = m->actionAt(lp.toPoint());
						printf("MENUDBG type %d local %.1f,%.1f global %.1f,%.1f menu %d,%d %dx%d action %s\n", (int)event->type(),
							lp.x(), lp.y(), gp.x(), gp.y(), m->x(), m->y(), m->width(), m->height(), a ? qPrintable(a->text()) : "-");
					}
				break;
				case QEvent::WindowTitleChange:
					if (QWidget *w = qobject_cast<QWidget*>(obj))
					{
						if (QWidget *bar = titleBars.value(w)) { bar->update(); }
					}
				break;
				case QEvent::KeyPress:
				case QEvent::KeyRelease:
				{
					QKeyEvent *ke = static_cast<QKeyEvent*>(event);

					if ((ke->key() == Qt::Key_Back) && obj->isWidgetType())
					{
						if (event->type() == QEvent::KeyRelease)
						{
							QTimer::singleShot(0, this, [this]() { goBack(); });
						}
						event->accept();
						return true;
					}
				}
				break;
				default:
				break;
			}
			return QObject::eventFilter(obj, event);
		}

	private:
		void goBack(void)
		{
			static bool asking = false;

			if (QWidget *popup = QApplication::activePopupWidget())
			{
				popup->close();
				return;
			}
			QWidget *w = QApplication::activeModalWidget();

			if (w == nullptr) { w = QApplication::activeWindow(); }

			if ((w != nullptr) && (w != consoleWindow))
			{
				w->close();
				return;
			}
			if (asking || (consoleWindow == nullptr)) { return; }

			asking = true;
			const bool quit = QMessageBox::question(consoleWindow, QStringLiteral("FCEUX"),
				pickText("Close the emulator?", "Закрити емулятор?")) == QMessageBox::Yes;
			asking = false;

			if (quit && consoleWindow)
			{
				consoleWindow->close();
			}
		}

		void showDialog(QDialog *dlg)
		{
			const Qt::WindowType type = dlg->windowType();

			if (!dlg->isWindow() || (type == Qt::Popup) || (type == Qt::ToolTip) || (type == Qt::SplashScreen) ||
			    (dlg->windowFlags() & Qt::FramelessWindowHint))
			{
				return;
			}
			// Android gives a new window neither the focus nor the Back key by itself
			QTimer::singleShot(0, dlg, [dlg]()
			{
				if (!dlg->isVisible()) { return; }
				dlg->raise();
				dlg->activateWindow();
			});

			if (qobject_cast<QMessageBox*>(dlg) || qobject_cast<QInputDialog*>(dlg) || qobject_cast<QProgressDialog*>(dlg))
			{	// Small, and they manage their own layout
				dlg->setMaximumWidth(dlg->screen()->availableGeometry().width() - 8);
				return;
			}
			if (!wanted.contains(dlg))
			{
				if (!decorate(dlg)) { return; }
			}
			fit(dlg);
			// The first native window comes with the size of the screen
			QTimer::singleShot(50, dlg, [this, dlg]() { if (dlg->isVisible()) { fit(dlg); } });
		}

		bool decorate(QDialog *dlg)
		{
			QLayout *inner = dlg->layout();

			if (inner == nullptr) { return false; }

			QSize size = inner->totalSizeHint().expandedTo(inner->totalMinimumSize());

			if (dlg->testAttribute(Qt::WA_Resized))
			{	// Asked for by the dialog itself, or restored from the last time
				size = size.expandedTo(dlg->size());
				if (size.height() > dlg->screen()->availableGeometry().height())
				{
					size.setHeight(qMax(inner->totalMinimumSize().height(), dlg->screen()->availableGeometry().height() * 3 / 4));
				}
			}

			dlg->setMinimumSize(0, 0);
			dlg->setMaximumSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);
			dlg->setSizeGripEnabled(false);

			QWidget *content = new QWidget;
			content->setLayout(inner); // takes the widgets along

			QScrollArea *scroll = new QScrollArea(dlg);
			scroll->setFrameShape(QFrame::NoFrame);
			scroll->setFocusPolicy(Qt::NoFocus);
			scroll->setWidgetResizable(true);
			scroll->setWidget(content);

			TouchTitleBar *bar = new TouchTitleBar(dlg);
			QVBoxLayout *outer = new QVBoxLayout(dlg);
			outer->setContentsMargins(2, 2, 2, 2);
			outer->setSpacing(0);
			outer->addWidget(bar);
			outer->addWidget(scroll, 1);
			bar->show();
			content->show();
			scroll->show();

			titleBars.insert(dlg, bar);
			wanted.insert(dlg, size);
			QObject::connect(dlg, &QObject::destroyed, this, [this](QObject *o)
			{
				titleBars.remove(o);
				wanted.remove(o);
				maximized.remove(o);
			});

			bar->onMaximize = [this, dlg]()
			{
				maximized[dlg] = !maximized.value(dlg, false);
				fit(dlg);
			};
			QPointer<TouchKeyboard> keys;
			bar->onKeyboard = [this, dlg, outer, keys]() mutable
			{
				if (!keys)
				{
					keys = new TouchKeyboard(dlg);
					keys->hide();
					outer->addWidget(keys);
				}
				keys->setVisible(keys->isHidden());
				keyboardShown[dlg] = !keys->isHidden();
				fit(dlg);
			};
			return true;
		}

		void fit(QDialog *dlg)
		{
			const QRect avail = dlg->screen()->availableGeometry();
			const int   bar = 34 + 4;
			const int   keys = keyboardShown.value(dlg, false) ? 6 * 34 : 0;
			const int   scrollBar = dlg->style()->pixelMetric(QStyle::PM_ScrollBarExtent);
			QRect r = avail;

			if (!maximized.value(dlg, false))
			{
				QSize s = wanted.value(dlg) + QSize(4, bar + keys);

				if (s.width()  > avail.width())  { s.rheight() += scrollBar; }
				if (s.height() > avail.height()) { s.rwidth()  += scrollBar; }
				s = s.expandedTo(QSize(qMin(260, avail.width()), 120)).boundedTo(avail.size());
				r = QRect(QPoint(0, 0), s);
				r.moveCenter(avail.center());
				if (!dlg->isModal()) { r.moveTop(avail.top()); }
			}
			dlg->setAttribute(Qt::WA_Moved);
			dlg->setGeometry(r);
		}

		void refitAll(void)
		{
			QTimer::singleShot(0, this, [this]()
			{
				for (QObject *o : wanted.keys())
				{
					QDialog *dlg = static_cast<QDialog*>(o);
					if (dlg->isVisible()) { fit(dlg); }
				}
			});
		}

		// The system may end the app at any time once it is in the background
		void stateChanged(Qt::ApplicationState state)
		{
			if ((nes_shm == nullptr) || (g_config == nullptr) || (consoleWindow == nullptr)) { return; }

			if ((state == Qt::ApplicationSuspended) || (state == Qt::ApplicationHidden))
			{
				if (suspended) { return; }
				suspended = true;
				s_padBits.store(0);

				FCEU_WRAPPER_SCOPED_LOCK();
				resumeAfter = !FCEUI_EmulationPaused();

				if (GameInfo != nullptr)
				{
					if (((GameInfo->type == GIT_CART) || (GameInfo->type == GIT_VSUNI)) && (currCartInfo != nullptr))
					{
						FCEU_SaveGameSave(currCartInfo);
					}
					if (AutoResumePlay)
					{
						FCEUSS_Save(FCEU_MakeFName(FCEUMKF_RESUMESTATE, 0, 0).c_str(), false);
					}
				}
				if (resumeAfter) { FCEUI_SetEmulationPaused(EMULATIONPAUSED_PAUSED); }
				SilenceSound(1);
				g_config->save();
			}
			else if ((state == Qt::ApplicationActive) && suspended)
			{
				suspended = false;
				FCEU_WRAPPER_SCOPED_LOCK();
				if (resumeAfter) { FCEUI_SetEmulationPaused(0); }
				SilenceSound(0);
			}
		}

		QHash<QObject*, QPointer<QWidget>> titleBars;
		QHash<QObject*, QSize> wanted;
		QHash<QObject*, bool>  maximized;
		QHash<QObject*, bool>  keyboardShown;
		bool suspended   = false;
		bool resumeAfter = false;
};

QPointer<QWidget> s_consoleArea;

#ifdef __ANDROID__
// stdout and stderr go nowhere on Android; send them to the system log
void *logThread(void *arg)
{
	const int fd = (int)(intptr_t)arg;
	char buf[1024];
	size_t n = 0;
	ssize_t r;

	while ((r = read(fd, buf + n, sizeof(buf) - 1 - n)) > 0)
	{
		n += r;
		size_t start = 0;
		for (size_t i = 0; i < n; i++)
		{
			if (buf[i] == '\n')
			{
				buf[i] = 0;
				__android_log_write(ANDROID_LOG_INFO, "fceux", buf + start);
				start = i + 1;
			}
		}
		memmove(buf, buf + start, n - start);
		n -= start;
		if (n >= sizeof(buf) - 1)
		{
			buf[n] = 0;
			__android_log_write(ANDROID_LOG_INFO, "fceux", buf);
			n = 0;
		}
	}
	return nullptr;
}

// The palettes and Lua scripts that a PC installation has next to the program
void unpackData(void)
{
	const QString config = QString::fromLocal8Bit(qgetenv("FCEUX_CONFIG_DIR"));

	if (config.isEmpty()) { return; }

	for (const char *name : { "palettes", "luaScripts" })
	{
		const QDir from(QStringLiteral("assets:/%1").arg(QLatin1String(name)));
		const QDir to(config + QLatin1Char('/') + QLatin1String(name));

		if (to.exists()) { continue; } // also when the user has changed or emptied it

		QDir().mkpath(to.path());

		for (const QString &file : from.entryList(QDir::Files))
		{
			const QString dest = to.filePath(file);

			if (QFile::copy(from.filePath(file), dest))
			{
				QFile::setPermissions(dest, QFile::ReadOwner | QFile::WriteOwner | QFile::ReadUser | QFile::WriteUser);
			}
		}
	}
}

void redirectOutput(void)
{
	int fds[2];
	pthread_t thread;

	if (pipe(fds) != 0) { return; }

	setvbuf(stdout, nullptr, _IOLBF, 0);
	setvbuf(stderr, nullptr, _IONBF, 0);
	dup2(fds[1], STDOUT_FILENO);
	dup2(fds[1], STDERR_FILENO);
	close(fds[1]);

	if (pthread_create(&thread, nullptr, logThread, (void*)(intptr_t)fds[0]) == 0)
	{
		pthread_detach(thread);
	}
}
#endif

} // namespace

//----------------------------------------------------------------------------
void TouchUi::setupEnvironment(void)
{
#ifdef __ANDROID__
	redirectOutput();

	// Set by FceuxActivity: the shared storage if the app may use it. Qt points HOME
	// at the private folder of the app, which no file dialog should start in.
	const char *storage = getenv("FCEUX_ANDROID_STORAGE");

	if (storage != nullptr)
	{
		setenv("HOME", storage, 1);
		if (chdir(storage) != 0) { perror("chdir"); }
	}
#endif
}
//----------------------------------------------------------------------------
void TouchUi::preInit(void)
{
#ifdef __ANDROID__
	// A long press is the right mouse button, which opens the context menus
	qputenv("QT_ANDROID_ENABLE_RIGHT_MOUSE_FROM_LONG_PRESS", "1");
	// SDL is only used for sound, gamepads and key codes. Qt owns the screen.
	qputenv("SDL_VIDEODRIVER", "dummy");
	qputenv("SDL_ACCELEROMETER_AS_JOYSTICK", "0");
#endif
	// The system file picker returns content URLs, not paths the core could open
	QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
	QCoreApplication::setAttribute(Qt::AA_DontUseNativeMenuBar);

	if (!qEnvironmentVariableIsSet("QT_SCALE_FACTOR"))
	{
		const int percent = qBound(40, QSettings().value(SCALE_KEY, DEFAULT_SCALE).toInt(), 200);
		qputenv("QT_SCALE_FACTOR", QByteArray::number(percent / 100.0));
	}
}
//----------------------------------------------------------------------------
void TouchUi::init(QApplication *app)
{
#ifdef __ANDROID__
	unpackData();
#endif
	new TouchManager(app);
}
//----------------------------------------------------------------------------
QWidget *TouchUi::createConsoleArea(consoleWin_t *win, QWidget *viewport)
{
	s_consoleArea = new TouchConsoleArea(win, viewport);
	return s_consoleArea;
}
//----------------------------------------------------------------------------
void TouchUi::addMenu(consoleWin_t *win, QMenu *optMenu)
{
	QMenu *menu = optMenu->addMenu(pickText("Touch Screen", "Сенсорний екран"));

	QAction *pad = menu->addAction(pickText("Show On-Screen Pad", "Показувати кнопки на екрані"));
	pad->setCheckable(true);
	QObject::connect(menu, &QMenu::aboutToShow, pad, [pad]()
	{
		TouchConsoleArea *area = static_cast<TouchConsoleArea*>(s_consoleArea.data());
		pad->setChecked(area && area->isPadVisible());
	});
	QObject::connect(pad, &QAction::triggered, pad, [](bool on)
	{
		if (s_consoleArea) { static_cast<TouchConsoleArea*>(s_consoleArea.data())->setPadVisible(on); }
	});

	QMenu *scale = menu->addMenu(pickText("Interface Size", "Розмір інтерфейсу"));
	QActionGroup *group = new QActionGroup(scale);
	const int current = QSettings().value(SCALE_KEY, DEFAULT_SCALE).toInt();

	for (int percent : { 50, 60, 70, 80, 90, 100, 120, 140 })
	{
		QAction *act = scale->addAction(QStringLiteral("%1%").arg(percent));
		act->setCheckable(true);
		act->setChecked(percent == current);
		group->addAction(act);
		QObject::connect(act, &QAction::triggered, win, [win, percent]()
		{
			QSettings().setValue(SCALE_KEY, percent);
			QMessageBox::information(win, QStringLiteral("FCEUX"),
				pickText("The new size is used the next time FCEUX starts.",
				         "Новий розмір запрацює після перезапуску FCEUX."));
		});
	}
}
//----------------------------------------------------------------------------
uint32_t TouchUi::padState(bool autoFireA, bool autoFireB)
{
	const uint32_t bits = s_padBits.load(std::memory_order_relaxed);
	uint32_t out = bits & 0xFF;

	if ((bits & PAD_FIRE_A) && autoFireA) { out |= PAD_A; }
	if ((bits & PAD_FIRE_B) && autoFireB) { out |= PAD_B; }

	return out;
}

#endif // FCEUX_TOUCH_UI
