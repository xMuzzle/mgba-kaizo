/* Runboard build of mGBA: joins a tracker room and runs the tracker without the player loading a script.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */
#include "TrackerController.h"

#include "ConfigController.h"
#include "CoreController.h"
#include "VFileDevice.h"
#ifdef ENABLE_SCRIPTING
#include "scripting/ScriptingController.h"
#endif

#include <functional>

#include <QApplication>
#include <QClipboard>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QNetworkReply>
#include <QPushButton>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

using namespace QGBA;

namespace {
// The room code as five single-digit cells, like the code boxes on the Runboard site.
// Digits only, shown as dots unless the player asks to see them (the window may be on a stream).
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
			cell->setAccessibleName(QObject::tr("Room code digit %1").arg(i + 1));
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

	// Takes typed or pasted text; anything that is not a digit is dropped
	void fill(const QString& text) {
		QString digits;
		QRegularExpressionMatch link = QRegularExpression("/r/([0-9]+)").match(text);
		for (QChar c : link.hasMatch() ? link.captured(1) : text) {
			if (c >= QLatin1Char('0') && c <= QLatin1Char('9') && digits.size() < LENGTH) {
				digits += c;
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
		if (text.size() == 1 && text[0] >= QLatin1Char('0') && text[0] <= QLatin1Char('9')) {
			m_cells[i]->setText(text);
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

QString TrackerController::cachePath() const {
	return QDir(ConfigController::configDir()).filePath("tracker-" + room() + ".lua");
}

void TrackerController::setStatus(const QString& status, bool show) {
	m_status = status;
	emit statusChanged(status);
	if (show) {
		emit message(tr("Runboard: %1").arg(status));
	}
}

void TrackerController::promptIfUnset() {
	if (hasRoom() || m_config->getQtOption("declined", TRACKER_GROUP).toBool()) {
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
	QLabel* intro = new QLabel(tr("Enter your five-digit room code.<br>"
		"No room yet? <a href=\"%1\">Create one on Runboard</a>").arg((site + "/create").toHtmlEscaped()), dialog);
	intro->setTextFormat(Qt::RichText);
	intro->setOpenExternalLinks(true);
	QLabel* codeLabel = new QLabel(tr("ROOM CODE"), dialog);
	QFont labelFont = QFontDatabase::systemFont(QFontDatabase::FixedFont);
	labelFont.setPixelSize(10);
	labelFont.setLetterSpacing(QFont::PercentageSpacing, 112);
	codeLabel->setFont(labelFont);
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
	connect(join, &QPushButton::clicked, dialog, [this, dialog, cells, note, join, later]() {
		if (join->property("done").toBool()) {
			dialog->accept();
			return;
		}
		const QString code = cells->code();
		if (code.size() != CodeCells::LENGTH) {
			note->setText(tr("Enter all five digits of the room code."));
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
		connect(reply, &QNetworkReply::finished, dialog, [this, reply, note, join, later, cells, code]() {
			reply->deleteLater();
			join->setEnabled(true);
			const int http = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
			if (reply->error() == QNetworkReply::NoError && http == 200) {
				const bool changed = code != room();
				m_config->setQtOption("room", code, TRACKER_GROUP);
				m_config->setQtOption("declined", false, TRACKER_GROUP);
				setStatus(tr("joined the room"));
				if (changed) {
					m_loaded = false;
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
	cells->complete = [join]() {
		join->click();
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
	cells->focusFirstEmpty();
}

void TrackerController::leave() {
	if (!hasRoom()) {
		return;
	}
	m_config->setQtOption("room", QString(), TRACKER_GROUP);
	m_loaded = false;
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

void TrackerController::scriptLog(const QString& line) {
	if (!m_loaded) {
		return;
	}
	setStatus(line);
}

void TrackerController::gameStarted(std::shared_ptr<CoreController> controller, ScriptingController* scripting) {
	m_scripting = scripting;
	if (!hasRoom() || m_loaded || m_fetching || !controller || !scripting) {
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
	fetchScript();
}

void TrackerController::fetchScript() {
	m_fetching = true;
	QNetworkRequest request(QUrl(server() + "/r/" + room() + "/script.lua?seat=" + seat()));
	request.setTransferTimeout(8000);
	QNetworkReply* reply = m_net.get(request);
	connect(reply, &QNetworkReply::finished, this, [this, reply]() {
		reply->deleteLater();
		m_fetching = false;
		const int http = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
		QByteArray source = reply->readAll();
		if (reply->error() == QNetworkReply::NoError && http == 200 && source.startsWith("-- Kaizo tracker")) {
			QSaveFile cache(cachePath());
			if (cache.open(QIODevice::WriteOnly)) {
				cache.write(source);
				cache.commit();
			}
			loadScript(source, false);
			return;
		}
		if (http == 404) {
			setStatus(tr("this room no longer exists"));
			return;
		}
		// Offline or the server is down: use the copy from last time. It keeps trying to connect by itself.
		QFile cache(cachePath());
		if (cache.open(QIODevice::ReadOnly)) {
			loadScript(cache.readAll(), true);
		} else {
			setStatus(tr("could not reach the server; will try again when the game restarts"));
		}
	});
}

void TrackerController::loadScript(const QByteArray& source, bool cached) {
#ifdef ENABLE_SCRIPTING
	if (!m_scripting || m_loaded) {
		return;
	}
	VFileDevice vf(source);
	if (m_scripting->load(vf, QStringLiteral("kaizo-tracker"))) {
		m_loaded = true;
		setStatus(cached ? tr("offline copy, connecting…") : tr("in the room, connecting…"));
	} else {
		setStatus(tr("Runboard failed to start"));
	}
#else
	Q_UNUSED(source);
	Q_UNUSED(cached);
#endif
}
