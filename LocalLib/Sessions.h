#pragma once

#include <stdint.h>
#include <stddef.h>

constexpr size_t MAX_SESSIONS = 8;
constexpr size_t TOKEN_LENGTH = 32;
constexpr uint32_t SESSION_IDLE_MS = 15UL * 60 * 1000;
constexpr uint32_t SESSION_LIFETIME_MS = 8UL * 60 * 60 * 1000;

struct PuSession {
	char authToken[TOKEN_LENGTH / 2];
	char username[FCSTS_ + 1];
	uint32_t address;
	uint32_t created;
	uint32_t lastActive;
	uint32_t lease; // non-zero and unique across slot reuse
	uint8_t accessLevel;
};

bool hasAccess(int32_t level);
bool isManager(uint8_t level);

// The PU has one active operator. Multiple clients of that operator can coexist.
// A PU identity change invalidates every session belonging to the former user.
class SessionStore {
public:
	using Revoked = void (*)(uint32_t);
	explicit SessionStore(Revoked onRevoked = nullptr) : revoked(onRevoked) {}

	int addSession(const char *token, uint32_t address, const char *name, uint8_t level, uint32_t now);
	int validateSession(const char *token, uint32_t address, uint32_t now);
	const PuSession *find(uint32_t lease, uint32_t now);
	void destroySession(size_t index);
	void expire(uint32_t now);
	void reconcile(const char *name, uint8_t level);
	void disconnect(uint8_t command, size_t index);
	bool setLimit(int32_t value);
	size_t limit() const { return capacity; }
	const PuSession &operator[](size_t index) const { return slots[index]; }

private:
	PuSession slots[MAX_SESSIONS]{};
	size_t capacity = MAX_SESSIONS;
	uint32_t nextLease = 0;
	Revoked revoked;
};

// A single bounded budget also limits work from clients that change addresses.
class LoginThrottle {
public:
	bool allow(uint32_t now);
	void success() { attempts = 0; }
private:
	uint32_t start = 0;
	unsigned attempts = 0;
};

extern SessionStore sessions;
void SessionCommand(uint8_t command, size_t sessionIndex);
