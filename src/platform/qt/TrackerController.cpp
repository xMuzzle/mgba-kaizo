/* Runboard build of mGBA: joins a tracker room and runs the tracker without the player loading a script.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */
#include "TrackerController.h"

#include "ConfigController.h"
#include "CoreController.h"
#ifdef ENABLE_SCRIPTING
#include "scripting/TrackerLink.h"
#endif

#ifdef RUNBOARD_VERIFY
#include <openssl/evp.h>
#endif

#include <mgba/core/core.h>
#include <mgba/core/thread.h>

#include <functional>

#include <QApplication>
#include <QBuffer>
#include <QClipboard>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QImage>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QNetworkReply>
#include <QPushButton>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QRegularExpressionValidator>
#include <QSaveFile>
#include <QStringList>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

using namespace QGBA;

namespace {
// The room code as five single-character cells, like the code boxes on the Runboard site.
// Letters and digits, capitalised, shown as dots unless the player asks to see them (the window may be on a stream).
class CodeCells : public QObject {
public:
	static const int LENGTH = 5;

	CodeCells(QWidget* parent, QHBoxLayout* row)
		: QObject(parent)
	{
		QFont font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
		font.setPixelSize(30);
		for (int i = 0; i < LENGTH; ++i) {
			QLineEdit* cell = new QLineEdit(parent);
			cell->setMaxLength(1);
			cell->setAlignment(Qt::AlignCenter);
			cell->setFixedSize(46, 60);
			cell->setFont(font);
			cell->setEchoMode(QLineEdit::Password);
			cell->setInputMethodHints(Qt::ImhDigitsOnly);
			cell->setContextMenuPolicy(Qt::NoContextMenu);
			cell->setAttribute(Qt::WA_MacShowFocusRect, false);
			cell->setAccessibleName(QObject::tr("Room code character %1").arg(i + 1));
			cell->setStyleSheet(QStringLiteral(
				"QLineEdit { color: #ffb224; border: 1px solid #25404c; border-radius: 3px; padding: 0;"
				" background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #11232d, stop:0.48 #11232d, stop:0.49 #07131a, stop:0.52 #07131a, stop:0.53 #11232d, stop:1 #11232d);"
				" selection-background-color: #25404c; selection-color: #ffb224; }"
				"QLineEdit:focus { border: 2px solid #ffb224; }"
				"QLineEdit:disabled { color: #8ea4ad; }"));
			cell->installEventFilter(this);
			row->addWidget(cell);
			m_cells.append(cell);
		}
	}

	QString code() const {
		QString code;
		for (QLineEdit* cell : m_cells) {
			code += cell->text();
		}
		return code;
	}

	// Takes typed or pasted text; anything that is not a letter or digit is dropped
	void fill(const QString& text) {
		QString digits;
		QRegularExpressionMatch link = QRegularExpression("/r/([A-Za-z0-9]+)").match(text);
		for (QChar c : link.hasMatch() ? link.captured(1) : text) {
			if (c.unicode() < 128 && c.isLetterOrNumber() && digits.size() < LENGTH) {
				digits += c.toUpper();
			}
		}
		for (int i = 0; i < LENGTH; ++i) {
			m_cells[i]->setText(i < digits.size() ? QString(digits[i]) : QString());
		}
		m_cells[qMin(digits.size(), LENGTH - 1)]->setFocus();
		if (digits.size() == LENGTH && complete) {
			complete();
		}
	}

	void setShown(bool shown) {
		for (QLineEdit* cell : m_cells) {
			cell->setEchoMode(shown ? QLineEdit::Normal : QLineEdit::Password);
		}
	}

	void setEnabled(bool enabled) {
		for (QLineEdit* cell : m_cells) {
			cell->setEnabled(enabled);
		}
	}

	void focusFirstEmpty() {
		for (QLineEdit* cell : m_cells) {
			if (cell->text().isEmpty()) {
				cell->setFocus();
				return;
			}
		}
		m_cells.last()->setFocus();
	}

	std::function<void()> complete;
	std::function<void()> edited;

protected:
	bool eventFilter(QObject* watched, QEvent* event) override {
		if (event->type() != QEvent::KeyPress) {
			return QObject::eventFilter(watched, event);
		}
		const int i = m_cells.indexOf(static_cast<QLineEdit*>(watched));
		QKeyEvent* key = static_cast<QKeyEvent*>(event);
		if (i < 0) {
			return false;
		}
		if (key->matches(QKeySequence::Paste)) {
			fill(QApplication::clipboard()->text());
			return true;
		}
		if (key->matches(QKeySequence::Copy) || key->matches(QKeySequence::Cut)) {
			return true;
		}
		switch (key->key()) {
		case Qt::Key_Backspace:
			if (m_cells[i]->text().isEmpty() && i > 0) {
				m_cells[i - 1]->clear();
				m_cells[i - 1]->setFocus();
			} else {
				m_cells[i]->clear();
			}
			if (edited) {
				edited();
			}
			return true;
		case Qt::Key_Delete:
			m_cells[i]->clear();
			return true;
		case Qt::Key_Left:
			if (i > 0) {
				m_cells[i - 1]->setFocus();
			}
			return true;
		case Qt::Key_Right:
			if (i < LENGTH - 1) {
				m_cells[i + 1]->setFocus();
			}
			return true;
		case Qt::Key_Return:
		case Qt::Key_Enter:
		case Qt::Key_Escape:
		case Qt::Key_Tab:
		case Qt::Key_Backtab:
			return false;
		}
		const QString text = key->text();
		if (text.size() == 1 && text[0].unicode() < 128 && text[0].isLetterOrNumber()) {
			m_cells[i]->setText(text.toUpper());
			if (edited) {
				edited();
			}
			if (i < LENGTH - 1) {
				m_cells[i + 1]->setFocus();
			} else if (code().size() == LENGTH && complete) {
				complete();
			}
			return true;
		}
		// Letters and symbols are not part of a room code
		return !text.isEmpty() && !(key->modifiers() & (Qt::ControlModifier | Qt::MetaModifier | Qt::AltModifier));
	}

private:
	QList<QLineEdit*> m_cells;
};
}

static const char* const TRACKER_GROUP = "tracker";
static const char* const DEFAULT_SERVER = "https://runboard.tgc-server.com";
// The public half of the key Runboard's tracker is signed with (Ed25519). Only a tracker carrying that signature is run.
static const unsigned char TRACKER_KEY[32] = {
	0x50, 0x3b, 0x67, 0xfc, 0x69, 0xd2, 0xf8, 0xa9, 0xaa, 0x2b, 0x01, 0xab, 0x8f, 0x52, 0x3f, 0xa1,
	0x15, 0x0b, 0xf4, 0xad, 0xa0, 0x79, 0x0f, 0x51, 0x3d, 0xbf, 0x06, 0xb9, 0xde, 0x99, 0x21, 0x90
};

TrackerController::TrackerController(ConfigController* config, QWidget* window)
	: QObject(window)
	, m_config(config)
	, m_window(window)
{
	m_status = hasRoom() ? tr("In a room: start a game to connect") : tr("Not in a room");
}

QString TrackerController::room() const {
	return m_config->getQtOption("room", TRACKER_GROUP).toString();
}

QString TrackerController::server() const {
	QString server = m_config->getQtOption("server", TRACKER_GROUP).toString();
	QUrl url(server);
	const QString host = url.host();
	const bool local = host == QLatin1String("localhost") || host == QLatin1String("127.0.0.1");
	// Anything but this computer must be HTTPS: the room code and the tracker logic travel over this
	if (server.isEmpty() || !url.isValid() || !(url.scheme() == QLatin1String("https") || (url.scheme() == QLatin1String("http") && local))) {
		return QString::fromLatin1(DEFAULT_SERVER);
	}
	while (server.endsWith('/')) {
		server.chop(1);
	}
	return server;
}

QString TrackerController::seat() {
	QString seat = m_config->getQtOption("seat", TRACKER_GROUP).toString();
	if (!QRegularExpression("^[0-9a-f]{12}$").match(seat).hasMatch()) {
		seat.clear();
		for (int i = 0; i < 12; ++i) {
			seat += QString::number(QRandomGenerator::system()->bounded(16), 16);
		}
		m_config->setQtOption("seat", seat, TRACKER_GROUP);
	}
	return seat;
}

void TrackerController::setStatus(const QString& status, bool show) {
	m_status = status;
	emit statusChanged(status);
	if (qEnvironmentVariableIsSet("RUNBOARD_DEBUG")) {
		qInfo("Runboard: %s", qUtf8Printable(status));
	}
	if (show) {
		emit message(tr("Runboard: %1").arg(status));
	}
}

QString TrackerController::displayName() const {
	const QString name = m_config->getQtOption("name", TRACKER_GROUP).toString();
	return QRegularExpression("^[A-Za-z0-9]{1,7}$").match(name).hasMatch() ? name : QString();
}

void TrackerController::promptIfUnset() {
	// Also asked once of someone who joined before names were part of joining
	if ((hasRoom() && !displayName().isEmpty()) || m_config->getQtOption("declined", TRACKER_GROUP).toBool()) {
		return;
	}
	joinDialog();
}

void TrackerController::joinDialog() {
	QDialog* dialog = new QDialog(m_window);
	dialog->setAttribute(Qt::WA_DeleteOnClose);
	dialog->setWindowTitle(tr("Join a Runboard room"));
	QVBoxLayout* layout = new QVBoxLayout(dialog);
	const QString site = server();
	QLabel* intro = new QLabel(tr("Enter your name and your five-character room code.<br>"
		"No room yet? <a href=\"%1\">Create one on Runboard</a>").arg((site + "/create").toHtmlEscaped()), dialog);
	intro->setTextFormat(Qt::RichText);
	intro->setOpenExternalLinks(true);
	QLabel* codeLabel = new QLabel(tr("ROOM CODE"), dialog);
	QFont labelFont = QFontDatabase::systemFont(QFontDatabase::FixedFont);
	labelFont.setPixelSize(10);
	labelFont.setLetterSpacing(QFont::PercentageSpacing, 112);
	codeLabel->setFont(labelFont);
	QLabel* nameLabel = new QLabel(tr("YOUR NAME"), dialog);
	nameLabel->setFont(labelFont);
	QLineEdit* nameEdit = new QLineEdit(displayName(), dialog);
	nameEdit->setMaxLength(7);
	nameEdit->setValidator(new QRegularExpressionValidator(QRegularExpression("[A-Za-z0-9]{0,7}"), nameEdit));
	nameEdit->setPlaceholderText(tr("Up to 7 letters or digits"));
	nameEdit->setMaximumWidth(220);
	QHBoxLayout* row = new QHBoxLayout;
	row->setSpacing(8);
	CodeCells* cells = new CodeCells(dialog, row);
	// Hidden unless asked for: this window may be on a stream or in a recording
	QPushButton* show = new QPushButton(tr("Show"), dialog);
	show->setCheckable(true);
	show->setAutoDefault(false);
	show->setFocusPolicy(Qt::TabFocus);
	row->addSpacing(6);
	row->addWidget(show);
	row->addStretch(1);
	connect(show, &QPushButton::toggled, dialog, [cells, show](bool on) {
		cells->setShown(on);
		show->setText(on ? tr("Hide") : tr("Show"));
	});
	QLabel* note = new QLabel(dialog);
	note->setWordWrap(true);
	note->setTextFormat(Qt::RichText);
	note->setOpenExternalLinks(true);
	QDialogButtonBox* buttons = new QDialogButtonBox(dialog);
	QPushButton* join = buttons->addButton(tr("Join"), QDialogButtonBox::AcceptRole);
	QPushButton* later = buttons->addButton(hasRoom() ? tr("Cancel") : tr("Play without Runboard"), QDialogButtonBox::RejectRole);
	layout->addWidget(intro);
	layout->addSpacing(6);
	layout->addWidget(nameLabel);
	layout->addWidget(nameEdit);
	layout->addSpacing(6);
	layout->addWidget(codeLabel);
	layout->addLayout(row);
	layout->addWidget(note);
	layout->addWidget(buttons);

	connect(later, &QPushButton::clicked, dialog, [this, dialog]() {
		if (!hasRoom()) {
			m_config->setQtOption("declined", true, TRACKER_GROUP);
		}
		dialog->reject();
	});
	connect(join, &QPushButton::clicked, dialog, [this, dialog, cells, note, join, later, nameEdit]() {
		if (join->property("done").toBool()) {
			dialog->accept();
			return;
		}
		const QString name = nameEdit->text();
		if (name.isEmpty()) {
			note->setText(tr("Enter the name to show on the board."));
			nameEdit->setFocus();
			return;
		}
		const QString code = cells->code();
		if (code.size() != CodeCells::LENGTH) {
			note->setText(tr("Enter all five characters of the room code."));
			cells->focusFirstEmpty();
			return;
		}
		if (!join->isEnabled()) {
			return;
		}
		join->setEnabled(false);
		note->setText(tr("Checking…"));
		QNetworkRequest request(QUrl(server() + "/api/r/" + code + "/players"));
		request.setTransferTimeout(8000);
		QNetworkReply* reply = m_net.get(request);
		connect(reply, &QNetworkReply::finished, dialog, [this, reply, note, join, later, cells, code, name, nameEdit]() {
			reply->deleteLater();
			join->setEnabled(true);
			const int http = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
			if (reply->error() == QNetworkReply::NoError && http == 200) {
				const bool changed = code != room() || name != displayName();
				m_config->setQtOption("name", name, TRACKER_GROUP);
				nameEdit->setEnabled(false);
				m_config->setQtOption("room", code, TRACKER_GROUP);
				m_config->setQtOption("declined", false, TRACKER_GROUP);
				setStatus(tr("joined the room"));
				if (changed) {
					emit needsReload();
				}
				// Link to the room's dashboard before closing; the link's text leaves the code out
				const QString page = server() + "/r/" + code + "#seat=" + seat();
				note->setText(tr("Joined. <a href=\"%1\">Open your room's dashboard</a>").arg(page.toHtmlEscaped()));
				cells->setEnabled(false);
				later->hide();
				join->setText(tr("Done"));
				join->setProperty("done", true);
			} else if (http == 404) {
				note->setText(tr("There is no room with that code."));
			} else if (http == 429) {
				note->setText(tr("Too many tries. Wait a minute and try again."));
			} else {
				note->setText(tr("Could not reach Runboard (%1).").arg(reply->errorString()));
			}
		});
	});
	cells->complete = [join, nameEdit]() {
		if (nameEdit->text().isEmpty()) {
			nameEdit->setFocus();
		} else {
			join->click();
		}
	};
	cells->edited = [note]() {
		note->clear();
	};
	join->setDefault(true);
	dialog->show();
	// Filled in for the room this computer is already in; no check is started for it
	const QString current = room();
	if (current.size() == CodeCells::LENGTH) {
		std::function<void()> complete;
		complete.swap(cells->complete);
		cells->fill(current);
		complete.swap(cells->complete);
	}
	if (nameEdit->text().isEmpty()) {
		nameEdit->setFocus();
	} else {
		cells->focusFirstEmpty();
	}
}

void TrackerController::leave() {
	if (!hasRoom()) {
		return;
	}
	m_config->setQtOption("room", QString(), TRACKER_GROUP);
	stop();
	setStatus(tr("left the room"));
	emit needsReload();
}

void TrackerController::openDashboard() {
	if (hasRoom()) {
		// The seat rides in the fragment, which browsers do not send to the server; the page keeps it and clears it
		QDesktopServices::openUrl(QUrl(server() + "/r/" + room() + "#seat=" + seat()));
	} else {
		joinDialog();
	}
}

// ---- The tracker ----
// A native port of the Lua tracker (kaizo_tracker.lua v25). It reads Pokémon Emerald's memory a few times a second
// and sends a snapshot to the room over the encrypted live link whenever something changed.

namespace {
const int TRACKER_VERSION = 26;
const int STEP = 5; // frames between looks at the game
const int AUTOSAVE_SECONDS = 60;
const int SAVE_SLOTS[] = { 7, 8, 9 };

const quint32 SB1P = 0x03005D8C, SB2P = 0x03005D90, STORP = 0x03005D94;
const quint32 PARTY = 0x020244EC, PCOUNT = 0x020244E9, ENEMY = 0x02024744, BTF = 0x02022FEC;
const quint32 FLAGS_OFF = 0x1270, BADGE1 = 0x867;
// Live battle state. gMain.inBattle is bit 1 of INBATTLE; gDisableStructs are 0x1C each with isFirstTurn at +0x16;
// gBattleResources holds the battleHistory pointer at +0x18.
const quint32 INBATTLE = 0x030026F9;
const quint32 BMONS = 0x02024084, BCOUNT = 0x0202406C, BIDX = 0x0202406E, BSIDE = 0x0202428E, BTIMER = 0x02024294, BWEATHER = 0x020243CC;
const quint32 BDISABLE = 0x020242BC, BRES = 0x020244A8;
const char* const ORDER[24] = { "GAEM", "GAME", "GEAM", "GEMA", "GMAE", "GMEA", "AGEM", "AGME", "AEGM", "AEMG", "AMGE", "AMEG",
	"EGAM", "EGMA", "EAGM", "EAMG", "EMGA", "EMAG", "MGAE", "MGEA", "MAGE", "MAEG", "MEGA", "MEAG" };

bool inRam(quint32 pointer) {
	return pointer >= 0x02000000 && pointer < 0x02040000;
}

quint32 r8(mCore* core, quint32 address) {
	return core->busRead8(core, address) & 0xFF;
}

quint32 r16(mCore* core, quint32 address) {
	return core->busRead16(core, address) & 0xFFFF;
}

quint32 r32(mCore* core, quint32 address) {
	return core->busRead32(core, address);
}

QByteArray range(mCore* core, quint32 address, int length) {
	QByteArray out(length, 0);
	for (int i = 0; i < length; ++i) {
		out[i] = static_cast<char>(core->busRead8(core, address + i));
	}
	return out;
}

quint32 u8(const QByteArray& raw, int at) {
	return static_cast<quint8>(raw[at]);
}

quint32 u16(const QByteArray& raw, int at) {
	return u8(raw, at) | (u8(raw, at + 1) << 8);
}

quint32 u32(const QByteArray& raw, int at) {
	return u16(raw, at) | (u16(raw, at + 2) << 16);
}

// The 48 encrypted bytes of a Pokémon, decrypted; `where` gives the offset of each of its four 12-byte parts
QByteArray decrypt(const QByteArray& raw, quint32 pers, quint32 otid, int* g, int* a, int* e, int* m) {
	const quint32 key = pers ^ otid;
	QByteArray dec(48, 0);
	for (int i = 0; i < 12; ++i) {
		const quint32 word = u32(raw, 0x20 + i * 4) ^ key;
		dec[i * 4] = static_cast<char>(word & 0xFF);
		dec[i * 4 + 1] = static_cast<char>((word >> 8) & 0xFF);
		dec[i * 4 + 2] = static_cast<char>((word >> 16) & 0xFF);
		dec[i * 4 + 3] = static_cast<char>((word >> 24) & 0xFF);
	}
	const char* order = ORDER[pers % 24];
	for (int i = 0; i < 4; ++i) {
		switch (order[i]) {
		case 'G': *g = i * 12; break;
		case 'A': *a = i * 12; break;
		case 'E': *e = i * 12; break;
		case 'M': *m = i * 12; break;
		}
	}
	return dec;
}

// The game's own text encoding, bytes [from, to) of raw. `full` also maps spaces and punctuation.
QString gameText(const QByteArray& raw, int from, int to, bool full) {
	QString out;
	for (int i = from; i < to; ++i) {
		const quint32 c = u8(raw, i);
		if (c == 0xFF) {
			break;
		}
		if (c >= 0xBB && c <= 0xD4) {
			out += QChar('A' + (c - 0xBB));
		} else if (c >= 0xD5 && c <= 0xEE) {
			out += QChar('a' + (c - 0xD5));
		} else if (c >= 0xA1 && c <= 0xAA) {
			out += QChar('0' + (c - 0xA1));
		} else if (full) {
			switch (c) {
			case 0x00: out += ' '; break;
			case 0xAB: out += '!'; break;
			case 0xAC: out += '?'; break;
			case 0xAD: out += '.'; break;
			case 0xAE: out += '-'; break;
			case 0xB3:
			case 0xB4: out += '\''; break;
			}
		}
	}
	return out;
}

QString list(const QStringList& items) {
	return "[" + items.join(",") + "]";
}

QString numbers(std::initializer_list<quint32> values) {
	QStringList items;
	for (quint32 value : values) {
		items << QString::number(value);
	}
	return list(items);
}
}

struct TrackerController::Mon {
	quint32 pers = 0, species = 0, level = 0, hp = 0, maxhp = 0;
	QString json;
};

bool TrackerController::decode(mCore* core, quint32 address, Mon* out) const {
	const QByteArray raw = range(core, address, 100);
	const quint32 pers = u32(raw, 0), otid = u32(raw, 4);
	if (!pers && !otid) {
		return false;
	}
	int g = 0, a = 0, e = 0, m = 0;
	const QByteArray dec = decrypt(raw, pers, otid, &g, &a, &e, &m);
	const quint32 species = u16(dec, g);
	if (species < 1 || species > 411) {
		return false;
	}
	QStringList moves;
	for (int i = 0; i < 4; ++i) {
		const quint32 id = u16(dec, a + i * 2);
		if (id > 0 && id < 355) {
			moves << QString::number(id);
		}
	}
	const quint32 ivs = u32(dec, m + 4);
	out->pers = pers;
	out->species = species;
	out->level = u8(raw, 0x54);
	out->hp = u16(raw, 0x56);
	out->maxhp = u16(raw, 0x58);
	out->json = QStringLiteral("{\"nick\":\"%1\",\"pers\":%2,\"sid\":%3,\"level\":%4,\"hp\":%5,\"maxhp\":%6,\"abil\":%7,\"moves\":%8,\"item\":%9,")
		.arg(gameText(raw, 8, 18, true)).arg(pers).arg(species).arg(out->level).arg(out->hp).arg(out->maxhp).arg((ivs >> 31) & 1).arg(list(moves)).arg(u16(dec, g + 2))
		+ QStringLiteral("\"fr\":%1,\"iv\":%2,\"ev\":%3,\"st\":%4,\"s1\":%5}")
		.arg(u8(dec, g + 9))
		.arg(numbers({ ivs & 31, (ivs >> 5) & 31, (ivs >> 10) & 31, (ivs >> 15) & 31, (ivs >> 20) & 31, (ivs >> 25) & 31 }))
		.arg(numbers({ u8(dec, e), u8(dec, e + 1), u8(dec, e + 2), u8(dec, e + 3), u8(dec, e + 4), u8(dec, e + 5) }))
		.arg(numbers({ out->maxhp, u16(raw, 0x5A), u16(raw, 0x5C), u16(raw, 0x5E), u16(raw, 0x60), u16(raw, 0x62) }))
		.arg(u32(raw, 0x50));
	return true;
}

// A boxed Pokémon carries experience, not a level; the server works the level out
QString TrackerController::decodeBox(mCore* core, quint32 address, int slot) const {
	const QByteArray raw = range(core, address, 80);
	const quint32 pers = u32(raw, 0), otid = u32(raw, 4);
	if (!pers && !otid) {
		return QString();
	}
	int g = 0, a = 0, e = 0, m = 0;
	const QByteArray dec = decrypt(raw, pers, otid, &g, &a, &e, &m);
	const quint32 species = u16(dec, g);
	if (species < 1 || species > 411) {
		return QString();
	}
	const quint32 ivs = u32(dec, m + 4);
	if ((ivs >> 30) & 1) {
		return QString(); // an egg
	}
	QStringList moves;
	for (int i = 0; i < 4; ++i) {
		const quint32 id = u16(dec, a + i * 2);
		if (id > 0 && id < 355) {
			moves << QString::number(id);
		}
	}
	return QStringLiteral("{\"slot\":%1,\"pers\":%2,\"sid\":%3,\"exp\":%4,\"item\":%5,\"abil\":%6,\"moves\":%7,\"iv\":%8,\"ev\":%9,")
		.arg(slot).arg(pers).arg(species).arg(u32(dec, g + 4)).arg(u16(dec, g + 2)).arg((ivs >> 31) & 1).arg(list(moves))
		.arg(numbers({ ivs & 31, (ivs >> 5) & 31, (ivs >> 10) & 31, (ivs >> 15) & 31, (ivs >> 20) & 31, (ivs >> 25) & 31 }))
		.arg(numbers({ u8(dec, e), u8(dec, e + 1), u8(dec, e + 2), u8(dec, e + 3), u8(dec, e + 4), u8(dec, e + 5) }))
		+ QStringLiteral("\"nick\":\"%1\"}").arg(gameText(raw, 8, 18, false));
}

// PC boxes: sent only when they change
void TrackerController::readBox(mCore* core) {
	const quint32 storage = r32(core, STORP);
	if (!inRam(storage)) {
		return;
	}
	QStringList mons;
	for (int i = 0; i < 420; ++i) {
		const QString mon = decodeBox(core, storage + 4 + i * 80, i);
		if (!mon.isEmpty()) {
			mons << mon;
		}
	}
	const QString box = list(mons);
	if (box != m_lastBox) {
		m_lastBox = box;
		m_box = box;
		m_boxDirty = true;
	}
}

QString TrackerController::readBattle(mCore* core) {
	const QString none = QStringLiteral("null");
	if (!(r8(core, INBATTLE) & 2)) {
		return none;
	}
	const int count = r8(core, BCOUNT);
	if (count < 2 || count > 4) {
		return none;
	}
	QStringList battlers;
	for (int b = 0; b < count; ++b) {
		const QByteArray raw = range(core, BMONS + b * 0x58, 0x58);
		const quint32 species = u16(raw, 0), hp = u16(raw, 0x28), level = u8(raw, 0x2A), maxhp = u16(raw, 0x2C);
		if (species < 1 || species > 411 || level < 1 || level > 100 || maxhp < 1 || hp > maxhp) {
			return none;
		}
		const quint32 index = r16(core, BIDX + b * 2);
		if (b == 0) {
			// The player's first battler must match the party slot it claims to come from, or these addresses are wrong
			Mon mine;
			if (index >= 6 || !decode(core, PARTY + index * 100, &mine) || mine.level != level || mine.maxhp != maxhp) {
				if (!m_saidMismatch) {
					m_saidMismatch = true;
					setStatus(tr("the battle did not match the party; battle details are not being sent"), false);
				}
				return none;
			}
		}
		QStringList stages;
		for (int i = 0; i < 8; ++i) {
			stages << QString::number(static_cast<int>(u8(raw, 0x18 + i)) - 6);
		}
		battlers << QStringLiteral("{\"b\":%1,\"pi\":%2,\"sid\":%3,\"level\":%4,\"hp\":%5,\"maxhp\":%6,\"st\":%7,\"stg\":%8,\"ab\":%9,")
			.arg(b).arg(index).arg(species).arg(level).arg(hp).arg(maxhp)
			.arg(numbers({ u16(raw, 2), u16(raw, 4), u16(raw, 6), u16(raw, 8), u16(raw, 10) }))
			.arg(list(stages)).arg(u8(raw, 0x20))
			+ QStringLiteral("\"ty\":%1,\"s1\":%2,\"s2\":%3,\"item\":%4,\"pers\":%5,\"mv\":%6,\"pp\":%7,\"ft\":%8}")
			.arg(numbers({ u8(raw, 0x21), u8(raw, 0x22) })).arg(u32(raw, 0x4C)).arg(u32(raw, 0x50)).arg(u16(raw, 0x2E)).arg(u32(raw, 0x48))
			.arg(numbers({ u16(raw, 0x0C), u16(raw, 0x0E), u16(raw, 0x10), u16(raw, 0x12) }))
			.arg(numbers({ u8(raw, 0x24), u8(raw, 0x25), u8(raw, 0x26), u8(raw, 0x27) }))
			.arg(r8(core, BDISABLE + b * 0x1C + 0x16) & 3);
	}
	const quint32 spikes0 = r8(core, BTIMER + 10), spikes1 = r8(core, BTIMER + 12 + 10), weather = r16(core, BWEATHER);
	if (weather > 0xFF || spikes0 > 3 || spikes1 > 3) {
		return none;
	}
	// Which of the player's moves the trainer AI has seen so far (it only reacts to those): battleHistory->usedMoves[0]
	quint32 seen[4] = { 0, 0, 0, 0 };
	const quint32 resources = r32(core, BRES);
	if (inRam(resources)) {
		const quint32 history = r32(core, resources + 0x18);
		if (inRam(history)) {
			for (int i = 0; i < 4; ++i) {
				const quint32 move = r16(core, history + i * 2);
				if (move <= 354) {
					seen[i] = move;
				}
			}
		}
	}
	return QStringLiteral("{\"f\":%1,\"w\":%2,\"ss\":%3,\"sp\":%4,\"seen\":%5,\"b\":%6}")
		.arg(r32(core, BTF)).arg(weather).arg(numbers({ r16(core, BSIDE), r16(core, BSIDE + 2) })).arg(numbers({ spikes0, spikes1 }))
		.arg(numbers({ seen[0], seen[1], seen[2], seen[3] })).arg(list(battlers));
}

void TrackerController::captureFoe(mCore* core, bool trainer) {
	QStringList mons;
	for (int i = 0; i < (trainer ? 6 : 1); ++i) {
		Mon mon;
		if (decode(core, ENEMY + i * 100, &mon)) {
			mons << mon.json;
		}
	}
	if (!mons.isEmpty()) {
		++m_foeSeq;
		m_foe = QStringLiteral("{\"k\":\"%1\",\"seq\":%2,\"mons\":%3}").arg(trainer ? "t" : "w").arg(m_foeSeq).arg(list(mons));
	}
}

void TrackerController::snapshot(mCore* core) {
	const quint32 sb1 = r32(core, SB1P);
	if (!inRam(sb1)) {
		return;
	}
	const int count = r8(core, PCOUNT);
	if (count > 6) {
		return;
	}
	QStringList party, owned;
	for (int i = 0; i < count; ++i) {
		Mon mon;
		if (decode(core, PARTY + i * 100, &mon)) {
			party << mon.json;
		}
		const quint32 pers = r32(core, PARTY + i * 100);
		if (pers) {
			owned << QString::number(pers);
		}
	}
	const quint32 storage = r32(core, STORP);
	if (inRam(storage)) {
		for (int i = 0; i < 420; ++i) {
			const quint32 pers = r32(core, storage + 4 + i * 80);
			if (pers) {
				owned << QString::number(pers);
			}
		}
	}
	int badges = 0, mask = 0;
	for (int i = 0; i < 8; ++i) {
		const quint32 id = BADGE1 + i;
		if ((r8(core, sb1 + FLAGS_OFF + (id >> 3)) >> (id & 7)) & 1) {
			++badges;
			mask |= 1 << i;
		}
	}
	const QString json = QStringLiteral("{\"g\":%1,\"n\":%2,\"badges\":%3,\"bm\":%4,\"party\":%5,\"owned\":%6,\"encounter\":%7,\"foe\":%8,\"bt\":%9}")
		.arg(r8(core, sb1 + 4)).arg(r8(core, sb1 + 5)).arg(badges).arg(mask).arg(list(party)).arg(list(owned))
		.arg(m_hasEncounter ? m_encounter : QStringLiteral("null")).arg(m_foe).arg(readBattle(core));
	if (json != m_last) {
		m_last = json;
		m_pending = json;
	}
}

// True once the player is past the naming screen and the game clock is running
bool TrackerController::nameChosen(mCore* core) const {
	if (m_frames - m_lastTick > 120) {
		return false;
	}
	const quint32 sb2 = r32(core, SB2P);
	if (!inRam(sb2)) {
		return false;
	}
	const quint32 first = r8(core, sb2);
	return first != 0 && first != 0xFF;
}

QString TrackerController::playerName(mCore* core) const {
	const QString chosen = displayName();
	if (!chosen.isEmpty()) {
		return chosen;
	}
	const quint32 sb2 = r32(core, SB2P);
	if (!inRam(sb2)) {
		return QString();
	}
	const QByteArray raw = range(core, sb2, 8);
	if (u8(raw, 0) == 0 || u8(raw, 0) == 0xFF) {
		return QString();
	}
	QString name;
	bool any = false;
	for (int i = 0; i < 8; ++i) {
		const quint32 c = u8(raw, i);
		if (c == 0xFF) {
			break;
		}
		const QString letter = gameText(raw, i, i + 1, false);
		any = any || !letter.isEmpty();
		name += letter.isEmpty() ? QStringLiteral("_") : letter;
	}
	return any ? name : QString();
}

void TrackerController::push(mCore* core) {
#ifdef ENABLE_SCRIPTING
	if (!nameChosen(core)) {
		if (!m_saidWaiting) {
			m_saidWaiting = true;
			setStatus(tr("waiting for the game to start"), false);
		}
		return;
	}
	const QString name = playerName(core);
	if (name.isEmpty()) {
		return;
	}
	if (m_linkName != name) {
		m_linkName = name;
		m_link->open(m_linkBase + "/api/k/" + m_key + "/ws/" + name);
	}
	if (m_link->state() != 2) {
		return; // still connecting; the link retries by itself
	}
	QString json = QStringLiteral("{\"cid\":\"%1\",\"v\":%2,").arg(seat()).arg(TRACKER_VERSION) + m_pending.mid(1);
	const bool withBox = m_boxDirty && !m_box.isEmpty();
	if (withBox) {
		json.chop(1);
		json += ",\"box\":" + m_box + "}";
	}
	m_link->send(json.toUtf8());
	m_lastPush = m_frames;
	m_lastPushTime = QDateTime::currentSecsSinceEpoch();
	m_pending.clear();
	if (withBox) {
		m_boxDirty = false;
	}
	if (!m_saidConnected) {
		m_saidConnected = true;
		setStatus(tr("connected as %1").arg(name));
	}
#else
	Q_UNUSED(core);
#endif
}

void TrackerController::drainLink() {
#ifdef ENABLE_SCRIPTING
	QByteArray message;
	while (m_link && m_link->recv(&message)) {
		if (message.contains("\"error\":\"room full\"") && !m_saidFull) {
			m_saidFull = true;
			setStatus(tr("this room is full (4 players max); nothing is being sent"));
		}
	}
#endif
}

void TrackerController::tick(mCore* core) {
	const quint32 sb2 = r32(core, SB2P);
	if (inRam(sb2)) {
		// The game's frame counter only moves while the game itself is running
		const int vblank = r8(core, sb2 + 0x12);
		if (m_lastVb >= 0 && vblank != m_lastVb) {
			m_lastTick = m_frames;
		}
		m_lastVb = vblank;
	}
	// Wild-encounter detection. The game builds the wild Pokémon BEFORE it resets the battle-type flags, so judge the
	// battle type a moment after the enemy slot changes, when the flags describe the battle that is starting.
	const quint32 enemy = r32(core, ENEMY);
	if (enemy != m_lastEnemy) {
		m_lastEnemy = enemy;
		m_candidate = enemy;
		m_candidateAt = m_frames + 45;
	}
	if (m_candidateAt >= 0 && m_frames >= m_candidateAt) {
		const quint32 want = m_candidate;
		m_candidateAt = -1;
		const quint32 type = r32(core, BTF);
		const quint32 sb1 = r32(core, SB1P);
		if (want && r32(core, ENEMY) == want && !(type & 0x10) && inRam(sb1)) {
			if (type & 0x08) {
				captureFoe(core, true);
				snapshot(core);
			} else {
				Mon mon;
				if (decode(core, ENEMY, &mon)) {
					++m_encounterSeq;
					m_hasEncounter = true;
					m_encounter = QStringLiteral("{\"seq\":%1,\"pers\":%2,\"sid\":%3,\"level\":%4,\"g\":%5,\"n\":%6}")
						.arg(m_encounterSeq).arg(mon.pers).arg(mon.species).arg(mon.level).arg(r8(core, sb1 + 4)).arg(r8(core, sb1 + 5));
					captureFoe(core, false);
					snapshot(core);
				}
			}
		}
	}
	if (m_frames % 15 == 0) {
		snapshot(core);
	}
	if (m_frames % 180 == 90) {
		readBox(core);
		if (m_boxDirty && m_pending.isEmpty() && !m_last.isEmpty()) {
			m_pending = m_last;
		}
	}
	const qint64 now = QDateTime::currentSecsSinceEpoch();
	// A heartbeat, so the room can tell a quiet player from one who has gone
	if (m_pending.isEmpty() && !m_last.isEmpty() && m_frames - m_lastPush >= 300 && now - m_lastPushTime >= 5) {
		m_pending = m_last;
	}
	if (!m_pending.isEmpty() && m_frames - m_lastPush >= 15) {
		push(core);
	}
	if (m_frames % 60 == 0 && now - m_lastSaveTime >= AUTOSAVE_SECONDS) {
		m_lastSaveTime = now;
		m_saveDue = nameChosen(core);
	}
}

void TrackerController::onFrame() {
	if (!m_running || !m_controller) {
		return;
	}
	++m_frames;
	if (m_frames % STEP) {
		return;
	}
	drainLink();
	{
		CoreController::Interrupter interrupter(m_controller);
		tick(m_controller->thread()->core);
	}
	if (m_saveDue) {
		// A rolling save state every minute, outside the pause above
		m_saveDue = false;
		m_controller->saveState(SAVE_SLOTS[m_slot]);
		m_slot = (m_slot + 1) % 3;
	}
}

void TrackerController::onReset() {
	if (!m_running || !m_controller) {
		return;
	}
	m_lastVb = -1;
	m_lastTick = -1000000000;
	m_pending.clear();
	m_last.clear();
	m_hasEncounter = false;
	m_candidateAt = -1;
	m_foe = QStringLiteral("null");
	m_lastBox.clear();
	m_box.clear();
	m_boxDirty = false;
	CoreController::Interrupter interrupter(m_controller);
	m_lastEnemy = r32(m_controller->thread()->core, ENEMY);
}

void TrackerController::stop() {
	stopScreen();
	if (m_controller) {
		disconnect(m_controller.get(), nullptr, this, nullptr);
	}
	m_controller.reset();
	++m_generation;
	if (m_script) {
		m_script = false;
		emit stopScript();
	}
	m_running = false;
	m_linkName.clear();
#ifdef ENABLE_SCRIPTING
	if (m_link) {
		m_link->close();
	}
#endif
}

void TrackerController::gameStarted(std::shared_ptr<CoreController> controller) {
	stop();
	if (!hasRoom() || !controller) {
		return;
	}
	mCore* core = controller->thread()->core;
	char code[16] = {};
	if (core->getGameCode) {
		core->getGameCode(core, code);
	}
	if (!QString::fromLatin1(code).contains(QLatin1String("BPEE"))) {
		setStatus(tr("this game is not Pokémon Emerald, so Runboard is off"), false);
		return;
	}
	m_controller = controller;
	connect(controller.get(), &CoreController::stopping, this, &TrackerController::stop);
	// Use what the room gave us last time straight away, then check with the server
	const QString key = m_config->getQtOption("key", TRACKER_GROUP).toString();
	const QString link = m_config->getQtOption("link", TRACKER_GROUP).toString();
	if (m_config->getQtOption("keyRoom", TRACKER_GROUP).toString() == room() && !key.isEmpty() && !link.isEmpty()) {
		begin(key, link);
	}
	fetchRoom();
}

void TrackerController::fetchRoom() {
	if (m_fetching) {
		return;
	}
	m_fetching = true;
	const QString asked = room();
	QNetworkRequest request(QUrl(server() + "/r/" + asked + "/link.json"));
	request.setTransferTimeout(8000);
	QNetworkReply* reply = m_net.get(request);
	connect(reply, &QNetworkReply::finished, this, [this, reply, asked]() {
		reply->deleteLater();
		m_fetching = false;
		if (asked != room()) {
			return;
		}
		const int http = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
		if (http == 404) {
			stop();
			setStatus(tr("this room no longer exists"));
			return;
		}
		const QJsonObject info = QJsonDocument::fromJson(reply->readAll()).object();
		const QString key = info.value("key").toString();
		const QUrl link(info.value("link").toString());
		const bool local = link.host() == QLatin1String("localhost") || link.host() == QLatin1String("127.0.0.1");
		// The link must be encrypted unless it stays on this computer
		const bool safe = link.scheme() == QLatin1String("wss") || (link.scheme() == QLatin1String("ws") && local);
		if (reply->error() != QNetworkReply::NoError || http != 200 || !QRegularExpression("^[0-9a-f]{16}$").match(key).hasMatch() || !safe) {
			if (!m_running && !m_script && m_key.isEmpty()) {
				setStatus(tr("could not reach the server; will try again when the game restarts"));
			}
			return;
		}
		m_config->setQtOption("key", key, TRACKER_GROUP);
		m_config->setQtOption("link", link.toString(), TRACKER_GROUP);
		m_config->setQtOption("keyRoom", asked, TRACKER_GROUP);
		if ((!m_running && !m_script) || key != m_key || link.toString() != m_linkBase) {
			begin(key, link.toString());
		}
	});
}

void TrackerController::begin(const QString& key, const QString& link) {
	if (!m_controller) {
		return;
	}
	// Drop whatever was reporting for the previous key
	++m_generation;
	if (m_script) {
		m_script = false;
		emit stopScript();
	}
	m_running = false;
#ifdef ENABLE_SCRIPTING
	if (m_link) {
		m_link->close();
	}
#endif
	m_key = key;
	m_linkBase = link;
	startScreen();
	fetchTracker();
}

bool TrackerController::shareScreen() const {
	const QVariant share = m_config->getQtOption("shareScreen", TRACKER_GROUP);
	return !share.isValid() || share.toBool();
}

void TrackerController::setShareScreen(bool share) {
	if (share == shareScreen()) {
		return;
	}
	m_config->setQtOption("shareScreen", share, TRACKER_GROUP);
	if (share) {
		startScreen();
	} else {
		stopScreen();
	}
}

void TrackerController::startScreen() {
#ifdef ENABLE_SCRIPTING
	stopScreen();
	if (!m_controller || m_key.isEmpty() || m_linkBase.isEmpty() || !shareScreen()) {
		return;
	}
	if (!m_screen) {
		m_screen = new TrackerLink(this);
		m_screen->setBinary(true);
	}
	m_screenClock.start();
	m_screenGrabAt = 0;
	m_screenSentAt = -10000;
	m_screenHash = 0;
	m_screen->open(m_linkBase + "/api/k/" + m_key + "/screen/" + seat());
	connect(m_controller.get(), &CoreController::frameAvailable, this, &TrackerController::onScreenFrame, Qt::UniqueConnection);
#endif
}

void TrackerController::stopScreen() {
#ifdef ENABLE_SCRIPTING
	if (m_screen) {
		m_screen->close();
	}
#endif
	m_watched = false;
}

void TrackerController::onScreenFrame() {
#ifdef ENABLE_SCRIPTING
	if (!m_screen || !m_controller || !shareScreen()) {
		return;
	}
	// The server answers every message with whether anyone in the room has this screen open
	QByteArray reply;
	while (m_screen->pending() > 0 && m_screen->recv(&reply)) {
		m_watched = reply == "1";
	}
	if (m_screen->state() != 2) {
		m_watched = false;
		return;
	}
	const qint64 now = m_screenClock.elapsed();
	if (!m_watched) {
		// Nobody is watching: send no pictures, only ask again every two seconds
		if (now - m_screenSentAt >= 2000) {
			m_screenSentAt = now;
			m_screen->send(QByteArray(1, '\0'));
		}
		return;
	}
	// About ten pictures a second, fewer if the connection cannot keep up
	if (now - m_screenGrabAt < 100 || m_screen->unsent() > 0) {
		return;
	}
	m_screenGrabAt = now;
	const QImage image = m_controller->getPixels().convertToFormat(QImage::Format_RGB888);
	if (image.isNull()) {
		return;
	}
	const uint hash = qHash(QByteArray::fromRawData(reinterpret_cast<const char*>(image.constBits()), image.sizeInBytes()));
	if (hash == m_screenHash && now - m_screenSentAt < 2000) {
		return; // the picture has not changed
	}
	m_screenHash = hash;
	m_screenSentAt = now;
	QByteArray png;
	QBuffer buffer(&png);
	buffer.open(QIODevice::WriteOnly);
	if (image.save(&buffer, "PNG", 40) && png.size() <= 120000) {
		m_screen->send(png);
	}
#endif
}

QString TrackerController::cachePath() const {
	return QDir(ConfigController::configDir()).filePath("runboard-tracker.lua");
}

bool TrackerController::verify(const QByteArray& source, const QByteArray& signature) {
#ifdef RUNBOARD_VERIFY
	if (signature.size() != 64 || source.isEmpty()) {
		return false;
	}
	bool ok = false;
	EVP_PKEY* key = EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, nullptr, TRACKER_KEY, sizeof(TRACKER_KEY));
	EVP_MD_CTX* context = EVP_MD_CTX_new();
	if (key && context && EVP_DigestVerifyInit(context, nullptr, nullptr, nullptr, key) == 1) {
		ok = EVP_DigestVerify(context, reinterpret_cast<const unsigned char*>(signature.constData()), signature.size(),
			reinterpret_cast<const unsigned char*>(source.constData()), source.size()) == 1;
	}
	EVP_MD_CTX_free(context);
	EVP_PKEY_free(key);
	return ok;
#else
	Q_UNUSED(source);
	Q_UNUSED(signature);
	return false;
#endif
}

// The tracker is published on the server so fixes reach players without a new emulator. It is fetched every time a
// game starts, checked against the signature, and kept for when the server cannot be reached.
void TrackerController::fetchTracker() {
#if defined(ENABLE_SCRIPTING) && defined(RUNBOARD_VERIFY)
	const int generation = m_generation;
	QNetworkRequest request(QUrl(server() + "/tracker.lua"));
	request.setTransferTimeout(8000);
	QNetworkReply* reply = m_net.get(request);
	connect(reply, &QNetworkReply::finished, this, [this, reply, generation]() {
		reply->deleteLater();
		if (generation != m_generation) {
			return;
		}
		const QByteArray source = reply->readAll();
		if (reply->error() != QNetworkReply::NoError || source.isEmpty()) {
			useTracker(QByteArray(), QByteArray(), false);
			return;
		}
		QNetworkRequest request(QUrl(server() + "/tracker.sig"));
		request.setTransferTimeout(8000);
		QNetworkReply* second = m_net.get(request);
		connect(second, &QNetworkReply::finished, this, [this, second, source, generation]() {
			second->deleteLater();
			if (generation != m_generation) {
				return;
			}
			useTracker(source, second->error() == QNetworkReply::NoError ? second->readAll() : QByteArray(), true);
		});
	});
#else
	startNative(QString());
#endif
}

static int trackerVersion(const QByteArray& source) {
	const QRegularExpressionMatch match = QRegularExpression("(?m)^local VERSION = (\\d+)").match(QString::fromUtf8(source.left(400)));
	return match.hasMatch() ? match.captured(1).toInt() : 0;
}

void TrackerController::useTracker(const QByteArray& fetched, const QByteArray& fetchedSignature, bool fresh) {
	QByteArray source = fetched, signature = fetchedSignature;
	const int known = m_config->getQtOption("trackerVersion", TRACKER_GROUP).toInt();
	// A fetched tracker must be signed and must not be older than one already seen here
	bool good = fresh && verify(source, signature) && trackerVersion(source) >= known;
	if (good) {
		QSaveFile file(cachePath()), sig(cachePath() + ".sig");
		if (file.open(QIODevice::WriteOnly) && sig.open(QIODevice::WriteOnly)) {
			file.write(source);
			sig.write(signature);
			file.commit();
			sig.commit();
		}
		m_config->setQtOption("trackerVersion", trackerVersion(source), TRACKER_GROUP);
	} else {
		// Offline, or what the server sent failed the check: use the copy kept from last time
		QFile file(cachePath()), sig(cachePath() + ".sig");
		if (file.open(QIODevice::ReadOnly) && sig.open(QIODevice::ReadOnly)) {
			source = file.readAll();
			signature = sig.readAll();
			good = verify(source, signature);
		}
	}
	if (!good) {
		startNative(fresh ? tr("the published tracker failed its signature check; using the built-in one") : QString());
		return;
	}
	const QUrl link(m_linkBase);
	QString host = link.host();
	const QByteArray header = QStringLiteral("RUNBOARD={host=\"%1\",key=\"%2\",link=\"%3\",seat=\"%4\",name=\"%5\",build=2}\n")
		.arg(host.remove(QRegularExpression("[^A-Za-z0-9.:-]")), m_key, link.toString(QUrl::FullyEncoded).remove(QRegularExpression("[\"\\\\\\n]")), seat(), displayName()).toUtf8();
	m_script = true;
	emit runScript(header + source);
}

void TrackerController::scriptStarted(bool ok) {
	if (!m_script) {
		return;
	}
	if (ok) {
		setStatus(tr("in the room, connecting…"));
	} else {
		m_script = false;
		emit stopScript();
		startNative(tr("the published tracker did not start; using the built-in one"));
	}
}

void TrackerController::scriptLog(const QString& line) {
	if (m_script && line == QLatin1String("runboard:update")) {
		// The server said over the live link that a newer tracker is published. Fetch it, check its signature
		// and swap it in while the game keeps running. At most once every ten minutes, so a tracker that cannot
		// be fetched or verified does not make this loop.
		const qint64 now = QDateTime::currentSecsSinceEpoch();
		if (now - m_lastReload >= 600) {
			m_lastReload = now;
			const int generation = m_generation;
			QTimer::singleShot(0, this, [this, generation]() {
				if (generation == m_generation && m_controller) {
					begin(m_key, m_linkBase);
				}
			});
		}
		return;
	}
	if (m_script && line.startsWith(QLatin1String("runboard:room="))) {
		// The room's creator replaced the room code. Remember the new one, so the join window and the dashboard
		// link use it. Never shown: this window may be on a stream.
		const QString code = line.mid(14);
		if (QRegularExpression("^[A-Z0-9]{5}$").match(code).hasMatch() && hasRoom() && code != room()) {
			if (m_config->getQtOption("keyRoom", TRACKER_GROUP).toString() == room()) {
				m_config->setQtOption("keyRoom", code, TRACKER_GROUP);
			}
			m_config->setQtOption("room", code, TRACKER_GROUP);
		}
		return;
	}
	if (m_script) {
		// The rolling save is routine and mGBA already says when a state is saved
		setStatus(line, !line.startsWith(QLatin1String("autosave")));
	}
}

// The tracker built into the emulator. It is the fallback: it cannot be updated without a new build.
void TrackerController::startNative(const QString& why) {
#ifdef ENABLE_SCRIPTING
	if (!m_controller) {
		return;
	}
	if (!m_link) {
		m_link = new TrackerLink(this);
	}
	m_link->close();
	m_linkName.clear();
	m_frames = 0;
	m_lastPush = -1000000000;
	m_lastPushTime = 0;
	m_lastSaveTime = QDateTime::currentSecsSinceEpoch();
	m_saidWaiting = m_saidConnected = m_saidFull = m_saidMismatch = false;
	m_foeSeq = 0;
	m_encounterSeq = 0;
	m_running = true;
	onReset();
	connect(m_controller.get(), &CoreController::frameAvailable, this, &TrackerController::onFrame, Qt::UniqueConnection);
	connect(m_controller.get(), &CoreController::didReset, this, &TrackerController::onReset, Qt::UniqueConnection);
	setStatus(why.isEmpty() ? tr("in the room, connecting…") : why);
#else
	Q_UNUSED(why);
	setStatus(tr("this build cannot connect to Runboard"));
#endif
}
