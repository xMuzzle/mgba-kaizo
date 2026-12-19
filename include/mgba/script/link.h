/* Kaizo Tracker fork: a persistent, encrypted link from scripts to a tracker server.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */
#ifndef M_SCRIPT_LINK_H
#define M_SCRIPT_LINK_H

#include <mgba-util/common.h>

CXX_GUARD_START

struct mScriptContext;

/* The frontend fills this in. Every function may be called from the emulation thread. */
struct mScriptLink {
	void* p;
	void (*open)(void* p, const char* url);
	void (*close)(void* p);
	void (*send)(void* p, const char* data, size_t len);
	size_t (*pending)(void* p);
	char* (*recv)(void* p, size_t* len); /* malloc'd; NULL when nothing is waiting */
	int (*state)(void* p);               /* 0 closed, 1 connecting, 2 open */
};

void mScriptContextAttachLink(struct mScriptContext* context, struct mScriptLink* link);

CXX_GUARD_END

#endif
