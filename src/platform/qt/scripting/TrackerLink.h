/* Runboard build: a persistent, encrypted WebSocket link scripts can use.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */
#pragma once

#include <QByteArray>
#include <QElapsedTimer>
#include <QMutex>
#include <QObject>
#include <QQueue>
#include <QSslSocket>
#include <QTimer>
#include <QUrl>

#include <mgba/script/link.h>

namespace QGBA {

// Lives in the GUI thread. open/close/send/recv/pending/state are safe to call from the emulation thread.
class TrackerLink : public QObject {
Q_OBJECT

public:
	TrackerLink(QObject* parent = nullptr);
	~TrackerLink();

	mScriptLink* handle() { return &m_handle; }

	void open(const QString& url);
	void close();
	void send(const QByteArray& message);
	int pending();
	bool recv(QByteArray* out);
	int state();
	// GUI thread only: send binary messages instead of text, and how much is still waiting to go out
	void setBinary(bool binary) { m_binary = binary; }
	qint64 unsent() const { return m_socket ? m_socket->bytesToWrite() : 0; }

signals:
	void statusChanged(const QString&);

private slots:
	void apply();
	void pump();
	void onConnected();
	void onReadyRead();
	void onDisconnected();
	void onError();
	void keepAlive();

private:
	enum State { CLOSED = 0, CONNECTING = 1, OPEN = 2 };

	void start();
	void drop(const QString& why);
	void writeFrame(int opcode, const QByteArray& payload);
	bool readFrames();

	mScriptLink m_handle{};

	QMutex m_mutex;
	QQueue<QByteArray> m_outbox;
	QQueue<QByteArray> m_inbox;
	QUrl m_wantUrl;
	bool m_want = false;
	int m_state = CLOSED;

	// GUI thread only
	QSslSocket* m_socket = nullptr;
	QUrl m_url;
	bool m_upgraded = false;
	bool m_binary = false;
	QByteArray m_key;
	QByteArray m_buffer;
	QByteArray m_fragment;
	int m_fragmentOp = 0;
	int m_backoff = 1000;
	QTimer m_retry;
	QTimer m_ping;
	QElapsedTimer m_lastHeard;
};

}
