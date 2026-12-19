/* Kaizo Tracker fork: script bindings for the tracker link (the global `link`).
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */
#include <mgba/script/context.h>

#include <mgba/script/link.h>
#include <mgba/script/macros.h>

mSCRIPT_DECLARE_STRUCT(mScriptLink);

static void _mScriptLinkOpen(struct mScriptLink* link, const char* url) {
	if (link->open && url) {
		link->open(link->p, url);
	}
}

static void _mScriptLinkClose(struct mScriptLink* link) {
	if (link->close) {
		link->close(link->p);
	}
}

static void _mScriptLinkSend(struct mScriptLink* link, struct mScriptString* data) {
	if (link->send && data) {
		link->send(link->p, data->buffer, data->size);
	}
}

static uint32_t _mScriptLinkPending(struct mScriptLink* link) {
	return link->pending ? (uint32_t) link->pending(link->p) : 0;
}

static struct mScriptValue* _mScriptLinkRecv(struct mScriptLink* link) {
	size_t len = 0;
	char* data = link->recv ? link->recv(link->p, &len) : NULL;
	struct mScriptValue* value = mScriptStringCreateEmpty(len);
	if (data) {
		memcpy(value->value.string->buffer, data, len);
		value->value.string->size = len;
		free(data);
	} else {
		value->value.string->size = 0;
	}
	return value;
}

static int32_t _mScriptLinkState(struct mScriptLink* link) {
	return link->state ? link->state(link->p) : 0;
}

mSCRIPT_DECLARE_STRUCT_VOID_METHOD(mScriptLink, open, _mScriptLinkOpen, 1, CHARP, url);
mSCRIPT_DECLARE_STRUCT_VOID_METHOD(mScriptLink, close, _mScriptLinkClose, 0);
mSCRIPT_DECLARE_STRUCT_VOID_METHOD(mScriptLink, send, _mScriptLinkSend, 1, STR, data);
mSCRIPT_DECLARE_STRUCT_METHOD(mScriptLink, U32, pending, _mScriptLinkPending, 0);
mSCRIPT_DECLARE_STRUCT_METHOD(mScriptLink, WSTR, recv, _mScriptLinkRecv, 0);
mSCRIPT_DECLARE_STRUCT_METHOD(mScriptLink, S32, state, _mScriptLinkState, 0);

mSCRIPT_DEFINE_STRUCT(mScriptLink)
	mSCRIPT_DEFINE_CLASS_DOCSTRING("A persistent, encrypted WebSocket link to a tracker server. It reconnects by itself.")
	mSCRIPT_DEFINE_DOCSTRING("Connect to a wss:// address and stay connected. Plain ws:// is only allowed to this computer.")
	mSCRIPT_DEFINE_STRUCT_METHOD(mScriptLink, open)
	mSCRIPT_DEFINE_DOCSTRING("Disconnect and stop reconnecting")
	mSCRIPT_DEFINE_STRUCT_METHOD(mScriptLink, close)
	mSCRIPT_DEFINE_DOCSTRING("Send one text message. While disconnected, the newest few are kept and sent on reconnect.")
	mSCRIPT_DEFINE_STRUCT_METHOD(mScriptLink, send)
	mSCRIPT_DEFINE_DOCSTRING("How many received messages are waiting")
	mSCRIPT_DEFINE_STRUCT_METHOD(mScriptLink, pending)
	mSCRIPT_DEFINE_DOCSTRING("Take the oldest waiting message (an empty string when there is none)")
	mSCRIPT_DEFINE_STRUCT_METHOD(mScriptLink, recv)
	mSCRIPT_DEFINE_DOCSTRING("0: closed, 1: connecting, 2: open")
	mSCRIPT_DEFINE_STRUCT_METHOD(mScriptLink, state)
mSCRIPT_DEFINE_END;

void mScriptContextAttachLink(struct mScriptContext* context, struct mScriptLink* link) {
	struct mScriptValue* value = mScriptValueAlloc(mSCRIPT_TYPE_MS_S(mScriptLink));
	value->value.opaque = link;
	mScriptContextSetGlobal(context, "link", value);
	mScriptContextSetDocstring(context, "link", "Singleton instance of struct::mScriptLink");
}
