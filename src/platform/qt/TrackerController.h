/* Runboard build of mGBA: joins a tracker room and runs the tracker without the player loading a script.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */
#pragma once

#include <QByteArray>
#include <QElapsedTimer>
#include <QList>
#include <QNetworkAccessManager>
#include <QObject>
#include <QString>

#include <memory>

struct mCore;

class QWidget;

namespace QGBA {

class ConfigController;
class CoreController;
class TrackerLink;

class TrackerController : public QObject {
Q_OBJECT

public:
	TrackerController(ConfigController* config, QWidget* window);

	QString room() const;
	QString server() const;
	bool hasRoom() const { return !room().isEmpty(); }
	QString status() const { return m_status; }
	bool shareScreen() const;

	// Called every time a game starts. Starts reporting to the joined room.
	void gameStarted(std::shared_ptr<CoreController> controller);
	void stop();

public slots:
	void promptIfUnset();
	void joinDialog();
	void leave();
	void openDashboard();
	void scriptLog(const QString& line);
	void scriptStarted(bool ok); // the window's answer to runScript
	void setShareScreen(bool share);

signals:
	void message(const QString&);
	void statusChanged(const QString&);
	void needsReload(); // the room changed while a game is running
	void runScript(const QByteArray& source); // run this verified tracker in the script engine
	void stopScript();

private:
	void setStatus(const QString& status, bool show = true);
	QString seat();
	void fetchRoom();
	void begin(const QString& key, const QString& link);
	void fetchTracker();
	void useTracker(const QByteArray& source, const QByteArray& signature, bool fresh);
	void startNative(const QString& why);
	static bool verify(const QByteArray& source, const QByteArray& signature);
	QString cachePath() const;

	// Screen sharing: the game picture, sent to the room only while someone there is watching
	void startScreen();
	void stopScreen();
	void onScreenFrame();

	// The tracker itself. Everything below reads the running game's memory and only runs while the core is paused for it.
	struct Mon;
	void onFrame();
	void onReset();
	void tick(mCore* core);
	bool decode(mCore* core, quint32 address, Mon* out) const;
	QString decodeBox(mCore* core, quint32 address, int slot) const;
	void readBox(mCore* core);
	QString readBattle(mCore* core);
	void captureFoe(mCore* core, bool trainer);
	void snapshot(mCore* core);
	bool nameChosen(mCore* core) const;
	QString playerName(mCore* core) const;
	QString displayName() const;
	void push(mCore* core);
	void drainLink();

	ConfigController* m_config;
	QWidget* m_window;
	QNetworkAccessManager m_net;
	bool m_fetching = false;
	QString m_status;

	std::shared_ptr<CoreController> m_controller;
	TrackerLink* m_link = nullptr;
	bool m_running = false; // the built-in tracker is reporting
	bool m_script = false; // the published tracker is reporting
	int m_generation = 0;
	qint64 m_lastReload = 0;
	TrackerLink* m_screen = nullptr;
	bool m_watched = false;
	uint m_screenHash = 0;
	qint64 m_screenGrabAt = 0;
	qint64 m_screenSentAt = 0;
	QElapsedTimer m_screenClock;
	QString m_key;
	QString m_linkBase;
	QString m_linkName;

	qint64 m_frames = 0;
	int m_lastVb = -1;
	qint64 m_lastTick = -1000000000;
	quint32 m_lastEnemy = 0;
	quint32 m_candidate = 0;
	qint64 m_candidateAt = -1;
	QString m_foe = QStringLiteral("null");
	int m_foeSeq = 0;
	bool m_hasEncounter = false;
	QString m_encounter;
	int m_encounterSeq = 0;
	QString m_last;
	QString m_pending;
	QString m_box;
	QString m_lastBox;
	bool m_boxDirty = false;
	qint64 m_lastPush = -1000000000;
	qint64 m_lastPushTime = 0;
	qint64 m_lastSaveTime = 0;
	int m_slot = 0;
	bool m_saveDue = false;
	bool m_saidWaiting = false;
	bool m_saidConnected = false;
	bool m_saidFull = false;
	bool m_saidMismatch = false;
};

}
