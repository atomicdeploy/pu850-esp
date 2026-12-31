#include "Sessions.h"
#include <string.h>

bool hasAccess(int32_t level) {
	return level > UnknownLevel_ && level < NotAccessLevel_;
}

bool isManager(uint8_t level) {
	return level == AdministerLevel_ || level == RemoteManagerLevel_ || level == DesignerLevel_;
}

static bool sameToken(const char *left, const char *right) {
	unsigned difference = 0;
	for (size_t i = 0; i < TOKEN_LENGTH / 2; ++i)
		difference |= static_cast<unsigned char>(left[i] ^ right[i]);
	return difference == 0;
}

void SessionStore::destroySession(size_t index) {
	if (index >= MAX_SESSIONS || !slots[index].lease) return;
	const uint32_t lease = slots[index].lease;
	slots[index] = {};
	if (revoked) revoked(lease);
}

void SessionStore::expire(uint32_t now) {
	for (size_t i = 0; i < capacity; ++i) {
		const PuSession &slot = slots[i];
		if (slot.lease && (now - slot.lastActive >= SESSION_IDLE_MS ||
		                   now - slot.created >= SESSION_LIFETIME_MS))
			destroySession(i);
	}
}

void SessionStore::reconcile(const char *name, uint8_t level) {
	for (size_t i = 0; i < capacity; ++i) {
		const PuSession &slot = slots[i];
		if (slot.lease && (level != slot.accessLevel || strcmp(name, slot.username)))
			destroySession(i);
	}
}

int SessionStore::addSession(const char *token, uint32_t address, const char *name,
                             uint8_t level, uint32_t now) {
	constexpr char empty[TOKEN_LENGTH / 2]{};
	if (!hasAccess(level) || !*name || !strcmp(name, "--") ||
	    strlen(name) > FCSTS_ || sameToken(token, empty)) return -1;

	expire(now);
	reconcile(name, level);
	int available = -1;
	for (size_t i = 0; i < capacity; ++i) {
		if (!slots[i].lease) {
			if (available < 0) available = static_cast<int>(i);
		} else if (sameToken(token, slots[i].authToken)) return -1;
	}
	if (available < 0) return -1;
	PuSession &slot = slots[available];
	memcpy(slot.authToken, token, sizeof(slot.authToken));
	strcpy(slot.username, name);
	slot.address = address;
	slot.accessLevel = level;
	slot.created = slot.lastActive = now;
	if (++nextLease == 0) ++nextLease;
	slot.lease = nextLease;
	return available;
}

int SessionStore::validateSession(const char *token, uint32_t address, uint32_t now) {
	expire(now);
	for (size_t i = 0; i < capacity; ++i) {
		PuSession &slot = slots[i];
		if (slot.lease && slot.address == address && sameToken(slot.authToken, token)) {
			slot.lastActive = now;
			return static_cast<int>(i);
		}
	}
	return -1;
}

const PuSession *SessionStore::find(uint32_t lease, uint32_t now) {
	if (!lease) return nullptr;
	expire(now);
	for (size_t i = 0; i < capacity; ++i)
		if (slots[i].lease == lease) return &slots[i];
	return nullptr;
}

void SessionStore::disconnect(uint8_t command, size_t index) {
	if (command != 2) return; // command 1 is reserved
	if (index == 0xff) {
		for (size_t i = 0; i < capacity; ++i) destroySession(i);
	} else destroySession(index);
}

bool SessionStore::setLimit(int32_t value) {
	if (value < 0 || value > static_cast<int32_t>(MAX_SESSIONS)) return false;
	capacity = static_cast<size_t>(value);
	for (size_t i = capacity; i < MAX_SESSIONS; ++i) destroySession(i);
	return true;
}

bool LoginThrottle::allow(uint32_t now) {
	if (!attempts || now - start >= 60000UL) {
		start = now;
		attempts = 0;
	}
	if (attempts >= 5) return false;
	++attempts;
	return true;
}

void SessionCommand(uint8_t command, size_t index) {
	sessions.disconnect(command, index);
}
