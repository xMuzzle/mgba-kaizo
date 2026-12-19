/* Runboard build of mGBA: joins a tracker room and runs the tracker without the player loading a script.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */
#pragma once

#include <QNetworkAccessManager>
#include <QObject>
#include <QString>

#include <memory>

class QWidget;

namespace QGBA {

class ConfigController;
class CoreController;
class ScriptingController;

class TrackerController : public QObject {
Q_OBJECT

public:
	TrackerController(ConfigController* config, QWidget* window);

	QString room() const;
	QString server() const;
	bool hasRoom() const { return !room().isEmpty(); }
	QString status() const { return m_status; }

	// Called every time a game starts. Loads the tracker for the joined room once per scripting context.
	void gameStarted(std::shared_ptr<CoreController> controller, ScriptingController* scripting);

public slots:
	void promptIfUnset();
	void joinDialog();
	void leave();
	void openDashboard();
	void scriptLog(const QString& line);

signals:
	void message(const QString&);
	void statusChanged(const QString&);
	void needsReload(); // the room changed while a game is running

private:
	void setStatus(const QString& status, bool show = true);
	QString seat();
	QString cachePath() const;
	void fetchScript();
	void loadScript(const QByteArray& source, bool cached);

	ConfigController* m_config;
	QWidget* m_window;
	QNetworkAccessManager m_net;
	ScriptingController* m_scripting = nullptr;
	bool m_loaded = false;
	bool m_fetching = false;
	QString m_status;
};

}
