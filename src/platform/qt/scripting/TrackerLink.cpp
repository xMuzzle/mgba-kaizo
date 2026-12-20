/* Runboard build: a persistent, encrypted WebSocket link scripts can use.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */
#include "scripting/TrackerLink.h"

#include <QCryptographicHash>
#include <QMutexLocker>
#include <QRandomGenerator>
#include <QtEndian>

#include <cstdlib>
#include <cstring>

using namespace QGBA;

static const int MAX_OUTBOX = 16;
static const int MAX_INBOX = 256;
static const qint64 MAX_MESSAGE = 4 * 1024 * 1024;

TrackerLink::TrackerLink(QObject* parent)
	: QObject(parent)
{
	m_handle.p = this;
	m_handle.open = [](void* p, const char* url) {
		static_cast<TrackerLink*>(p)->open(QString::fromUtf8(url));
	};
	m_handle.close = [](void* p) {
		static_cast<TrackerLink*>(p)->close();
	};
	m_handle.send = [](void* p, const char* data, size_t len) {
		static_cast<TrackerLink*>(p)->send(QByteArray(data, static_cast<int>(len)));
	};
	m_handle.pending = [](void* p) -> size_t {
		return static_cast<TrackerLink*>(p)->pending();
	};
	m_handle.recv = [](void* p, size_t* len) -> char* {
		QByteArray message;
		if (!static_cast<TrackerLink*>(p)->recv(&message)) {
			return nullptr;
		}
		char* out = static_cast<char*>(malloc(message.size() + 1));
		memcpy(out, message.constData(), message.size());
		out[message.size()] = 0;
		*len = message.size();
		return out;
	};
	m_handle.state = [](void* p) -> int {
		return static_cast<TrackerLink*>(p)->state();
	};

	m_retry.setSingleShot(true);
	connect(&m_retry, &QTimer::timeout, this, &TrackerLink::start);
	m_ping.setInterval(20000);
	connect(&m_ping, &QTimer::timeout, this, &TrackerLink::keepAlive);
}

TrackerLink::~TrackerLink() {
	m_want = false;
	if (m_socket) {
		m_socket->disconnect(this);
		m_socket->abort();
	}
}

// ---- callable from any thread ----

void TrackerLink::open(const QString& url) {
	{
		QMutexLocker locker(&m_mutex);
		m_wantUrl = QUrl(url);
		m_want = true;
	}
	QMetaObject::invokeMethod(this, "apply", Qt::QueuedConnection);
}

void TrackerLink::close() {
	{
		QMutexLocker locker(&m_mutex);
		m_want = false;
		m_outbox.clear();
	}
	QMetaObject::invokeMethod(this, "apply", Qt::QueuedConnection);
}

void TrackerLink::send(const QByteArray& message) {
	{
		QMutexLocker locker(&m_mutex);
		m_outbox.enqueue(message);
		while (m_outbox.size() > MAX_OUTBOX) {
			m_outbox.dequeue();
		}
	}
	QMetaObject::invokeMethod(this, "pump", Qt::QueuedConnection);
}

int TrackerLink::pending() {
	QMutexLocker locker(&m_mutex);
	return m_inbox.size();
}

bool TrackerLink::recv(QByteArray* out) {
	QMutexLocker locker(&m_mutex);
	if (m_inbox.isEmpty()) {
		return false;
	}
	*out = m_inbox.dequeue();
	return true;
}

int TrackerLink::state() {
	QMutexLocker locker(&m_mutex);
	return m_state;
}

// ---- GUI thread ----

void TrackerLink::apply() {
	QUrl url;
	bool want;
	{
		QMutexLocker locker(&m_mutex);
		url = m_wantUrl;
		want = m_want;
	}
	if (!want) {
		m_retry.stop();
		drop(QString());
		return;
	}
	if (url == m_url && (m_socket || m_retry.isActive())) {
		return;
	}
	m_url = url;
	m_backoff = 1000;
	drop(QString());
	start();
}

void TrackerLink::start() {
	{
		QMutexLocker locker(&m_mutex);
		if (!m_want) {
			return;
		}
	}
	const QString scheme = m_url.scheme().toLower();
	const QString host = m_url.host();
	const bool local = host == QLatin1String("localhost") || host == QLatin1String("127.0.0.1") || host == QLatin1String("::1");
	if (host.isEmpty() || (scheme != QLatin1String("wss") && !(scheme == QLatin1String("ws") && local))) {
		// Unencrypted links are only allowed to this computer
		emit statusChanged(tr("Runboard link: refused %1 (only wss:// is allowed)").arg(m_url.toString(QUrl::RemoveQuery)));
		QMutexLocker locker(&m_mutex);
		m_want = false;
		m_state = CLOSED;
		return;
	}
	m_socket = new QSslSocket(this);
	m_upgraded = false;
	m_buffer.clear();
	m_fragment.clear();
	connect(m_socket, &QIODevice::readyRead, this, &TrackerLink::onReadyRead);
	connect(m_socket, &QAbstractSocket::disconnected, this, &TrackerLink::onDisconnected);
	connect(m_socket, QOverload<QAbstractSocket::SocketError>::of(&QAbstractSocket::error), this, &TrackerLink::onError);
	{
		QMutexLocker locker(&m_mutex);
		m_state = CONNECTING;
	}
	if (scheme == QLatin1String("wss")) {
		// The default peer verification stays on: the certificate must be valid for this host
		connect(m_socket, &QSslSocket::encrypted, this, &TrackerLink::onConnected);
		m_socket->connectToHostEncrypted(host, m_url.port(443));
	} else {
		connect(m_socket, &QAbstractSocket::connected, this, &TrackerLink::onConnected);
		m_socket->connectToHost(host, m_url.port(80));
	}
}

void TrackerLink::onConnected() {
	QByteArray raw(16, 0);
	for (int i = 0; i < raw.size(); ++i) {
		raw[i] = static_cast<char>(QRandomGenerator::system()->bounded(256));
	}
	m_key = raw.toBase64();
	QByteArray path = m_url.path(QUrl::FullyEncoded).toUtf8();
	if (path.isEmpty()) {
		path = "/";
	}
	if (m_url.hasQuery()) {
		path += "?" + m_url.query(QUrl::FullyEncoded).toUtf8();
	}
	QByteArray hostHeader = m_url.host().toUtf8();
	if (m_url.port() > 0) {
		hostHeader += ":" + QByteArray::number(m_url.port());
	}
	QByteArray request = "GET " + path + " HTTP/1.1\r\nHost: " + hostHeader +
		"\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: " + m_key +
		"\r\nSec-WebSocket-Version: 13\r\nUser-Agent: mGBA-Runboard\r\n\r\n";
	m_socket->write(request);
	m_lastHeard.start();
}

void TrackerLink::onReadyRead() {
	if (!m_socket) {
		return;
	}
	m_buffer += m_socket->readAll();
	m_lastHeard.start();
	if (!m_upgraded) {
		int end = m_buffer.indexOf("\r\n\r\n");
		if (end < 0) {
			if (m_buffer.size() > 16384) {
				drop(tr("bad reply"));
			}
			return;
		}
		const QByteArray head = m_buffer.left(end);
		m_buffer.remove(0, end + 4);
		const QByteArray expect = QCryptographicHash::hash(m_key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11", QCryptographicHash::Sha1).toBase64();
		bool accepted = false;
		const QList<QByteArray> lines = head.split('\n');
		for (const QByteArray& line : lines) {
			int colon = line.indexOf(':');
			if (colon > 0 && line.left(colon).trimmed().toLower() == "sec-websocket-accept") {
				accepted = line.mid(colon + 1).trimmed() == expect;
			}
		}
		if (!head.startsWith("HTTP/1.") || head.mid(8, 5) != " 101 " || !accepted) {
			drop(tr("the server refused the link"));
			return;
		}
		m_upgraded = true;
		m_backoff = 1000;
		{
			QMutexLocker locker(&m_mutex);
			m_state = OPEN;
		}
		m_ping.start();
		emit statusChanged(tr("Runboard link: connected"));
		pump();
	}
	if (!readFrames()) {
		drop(tr("bad data"));
	}
}

bool TrackerLink::readFrames() {
	while (m_socket && m_upgraded) {
		if (m_buffer.size() < 2) {
			return true;
		}
		const uchar* d = reinterpret_cast<const uchar*>(m_buffer.constData());
		const bool fin = d[0] & 0x80;
		const int opcode = d[0] & 0x0F;
		const bool masked = d[1] & 0x80;
		quint64 len = d[1] & 0x7F;
		int header = 2;
		if (len == 126) {
			if (m_buffer.size() < 4) {
				return true;
			}
			len = qFromBigEndian<quint16>(d + 2);
			header = 4;
		} else if (len == 127) {
			if (m_buffer.size() < 10) {
				return true;
			}
			len = qFromBigEndian<quint64>(d + 2);
			header = 10;
		}
		if (masked || (d[0] & 0x70) || len > static_cast<quint64>(MAX_MESSAGE)) {
			return false; // servers never mask, no extensions were negotiated
		}
		if (static_cast<quint64>(m_buffer.size()) < header + len) {
			return true;
		}
		const QByteArray payload = m_buffer.mid(header, static_cast<int>(len));
		m_buffer.remove(0, header + static_cast<int>(len));
		switch (opcode) {
		case 0x0: // continuation
		case 0x1: // text
		case 0x2: // binary
			if (opcode != 0) {
				m_fragment.clear();
				m_fragmentOp = opcode;
			}
			if (m_fragment.size() + payload.size() > MAX_MESSAGE) {
				return false;
			}
			m_fragment += payload;
			if (fin) {
				QMutexLocker locker(&m_mutex);
				m_inbox.enqueue(m_fragment);
				while (m_inbox.size() > MAX_INBOX) {
					m_inbox.dequeue();
				}
				m_fragment.clear();
			}
			break;
		case 0x8: // close
			writeFrame(0x8, payload.left(2));
			drop(tr("closed by the server"));
			return true;
		case 0x9: // ping
			writeFrame(0xA, payload);
			break;
		case 0xA: // pong
			break;
		default:
			return false;
		}
	}
	return true;
}

void TrackerLink::writeFrame(int opcode, const QByteArray& payload) {
	if (!m_socket || !m_upgraded) {
		return;
	}
	QByteArray frame;
	frame.append(static_cast<char>(0x80 | opcode));
	const int len = payload.size();
	if (len < 126) {
		frame.append(static_cast<char>(0x80 | len));
	} else if (len < 65536) {
		frame.append(static_cast<char>(0x80 | 126));
		frame.append(static_cast<char>(len >> 8));
		frame.append(static_cast<char>(len & 0xFF));
	} else {
		frame.append(static_cast<char>(0x80 | 127));
		for (int shift = 56; shift >= 0; shift -= 8) {
			frame.append(static_cast<char>((static_cast<quint64>(len) >> shift) & 0xFF));
		}
	}
	quint32 mask = QRandomGenerator::system()->generate();
	char key[4] = { static_cast<char>(mask), static_cast<char>(mask >> 8), static_cast<char>(mask >> 16), static_cast<char>(mask >> 24) };
	frame.append(key, 4);
	int start = frame.size();
	frame.append(payload);
	char* body = frame.data() + start;
	for (int i = 0; i < len; ++i) {
		body[i] ^= key[i & 3];
	}
	m_socket->write(frame);
}

void TrackerLink::pump() {
	if (!m_socket || !m_upgraded) {
		return;
	}
	while (true) {
		QByteArray message;
		{
			QMutexLocker locker(&m_mutex);
			if (m_outbox.isEmpty()) {
				break;
			}
			message = m_outbox.dequeue();
		}
		writeFrame(m_binary ? 0x2 : 0x1, message);
	}
}

void TrackerLink::keepAlive() {
	if (!m_socket || !m_upgraded) {
		return;
	}
	if (m_lastHeard.isValid() && m_lastHeard.elapsed() > 65000) {
		drop(tr("timed out"));
		return;
	}
	writeFrame(0x9, QByteArray());
}

void TrackerLink::onDisconnected() {
	drop(tr("disconnected"));
}

void TrackerLink::onError() {
	drop(m_socket ? m_socket->errorString() : tr("error"));
}

void TrackerLink::drop(const QString& why) {
	m_ping.stop();
	const bool had = m_socket != nullptr;
	if (m_socket) {
		m_socket->disconnect(this);
		m_socket->abort();
		m_socket->deleteLater();
		m_socket = nullptr;
	}
	m_upgraded = false;
	bool want;
	{
		QMutexLocker locker(&m_mutex);
		want = m_want;
		m_state = want ? CONNECTING : CLOSED;
	}
	if (had && !why.isEmpty()) {
		emit statusChanged(tr("Runboard link: %1").arg(why));
	}
	if (want && !why.isNull() && !m_retry.isActive()) {
		m_retry.start(m_backoff);
		m_backoff = qMin(m_backoff * 2, 30000);
	}
}
