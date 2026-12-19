/* Kaizo Tracker fork: joins a tracker room and runs the tracker without the player loading a script.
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

#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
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

static const char* const TRACKER_GROUP = "tracker";
static const char* const DEFAULT_SERVER = "https://kaizo.tgc-server.com";

TrackerController::TrackerController(ConfigController* config, QWidget* window)
	: QObject(window)
	, m_config(config)
	, m_window(window)
{
	m_status = hasRoom() ? tr("Room %1: start a game to connect").arg(room()) : tr("Not in a room");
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
		emit message(tr("Tracker: %1").arg(status));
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
	dialog->setWindowTitle(tr("Join a tracker room"));
	QVBoxLayout* layout = new QVBoxLayout(dialog);
	const QString site = server();
	QLabel* intro = new QLabel(tr("Enter your room code, or paste the invite link.<br>Your run then shows up on the room's dashboard while you play.<br><br>"
		"No room yet? Create one at <a href=\"%1\">%1</a>").arg(site.toHtmlEscaped()), dialog);
	intro->setTextFormat(Qt::RichText);
	intro->setOpenExternalLinks(true);
	QLineEdit* edit = new QLineEdit(dialog);
	edit->setPlaceholderText(tr("Room code"));
	edit->setText(room());
	QLabel* note = new QLabel(dialog);
	note->setWordWrap(true);
	note->setTextFormat(Qt::RichText);
	note->setOpenExternalLinks(true);
	QDialogButtonBox* buttons = new QDialogButtonBox(dialog);
	QPushButton* join = buttons->addButton(tr("Join"), QDialogButtonBox::AcceptRole);
	QPushButton* later = buttons->addButton(hasRoom() ? tr("Cancel") : tr("Play without the tracker"), QDialogButtonBox::RejectRole);
	layout->addWidget(intro);
	layout->addWidget(edit);
	layout->addWidget(note);
	layout->addWidget(buttons);

	connect(later, &QPushButton::clicked, dialog, [this, dialog]() {
		if (!hasRoom()) {
			m_config->setQtOption("declined", true, TRACKER_GROUP);
		}
		dialog->reject();
	});
	connect(join, &QPushButton::clicked, dialog, [this, dialog, edit, note, join, later]() {
		if (join->property("done").toBool()) {
			dialog->accept();
			return;
		}
		QString code = edit->text().trimmed();
		QRegularExpressionMatch link = QRegularExpression("/r/([A-Za-z0-9]+)").match(code);
		if (link.hasMatch()) {
			code = link.captured(1);
		}
		code = code.toLower();
		if (!QRegularExpression("^[a-z0-9]{3,32}$").match(code).hasMatch()) {
			note->setText(tr("That does not look like a room code."));
			return;
		}
		join->setEnabled(false);
		note->setText(tr("Checking…"));
		QNetworkRequest request(QUrl(server() + "/api/r/" + code + "/players"));
		request.setTransferTimeout(8000);
		QNetworkReply* reply = m_net.get(request);
		connect(reply, &QNetworkReply::finished, dialog, [this, dialog, reply, note, join, later, edit, code]() {
			reply->deleteLater();
			join->setEnabled(true);
			const int http = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
			if (reply->error() == QNetworkReply::NoError && http == 200) {
				const bool changed = code != room();
				m_config->setQtOption("room", code, TRACKER_GROUP);
				m_config->setQtOption("declined", false, TRACKER_GROUP);
				setStatus(tr("joined room %1").arg(code));
				if (changed) {
					m_loaded = false;
					emit needsReload();
				}
				// Show where the room's dashboard is before closing
				const QString page = server() + "/r/" + code;
				note->setText(tr("Joined room %1. Your dashboard:<br><a href=\"%2\">%2</a>").arg(code, page.toHtmlEscaped()));
				edit->setEnabled(false);
				later->hide();
				join->setText(tr("Done"));
				join->setProperty("done", true);
			} else if (http == 404) {
				note->setText(tr("There is no room with that code."));
			} else if (http == 429) {
				note->setText(tr("Too many tries. Wait a minute and try again."));
			} else {
				note->setText(tr("Could not reach the tracker server (%1).").arg(reply->errorString()));
			}
		});
	});
	connect(edit, &QLineEdit::returnPressed, join, &QPushButton::click);
	dialog->show();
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
		QDesktopServices::openUrl(QUrl(server() + "/r/" + room()));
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
		setStatus(tr("this game is not Pokémon Emerald, so the tracker is off"), false);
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
			setStatus(tr("room %1 no longer exists").arg(room()));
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
		setStatus(cached ? tr("room %1 (offline copy), connecting…").arg(room()) : tr("room %1, connecting…").arg(room()));
	} else {
		setStatus(tr("the tracker failed to start"));
	}
#else
	Q_UNUSED(source);
	Q_UNUSED(cached);
#endif
}
