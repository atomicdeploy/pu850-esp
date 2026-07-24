#pragma once
#include "../ASA0002E.h"

struct ShellSession;

// Constants to define the parameter types
typedef enum {
	TYPE_STRING = 0x0,
	TYPE_INT    = 0x1,
} ParameterType;

#define FLAG_READONLY 0x80

// enum ParameterType type;

// Struct to store device parameters
typedef const struct {
	const C8* name;
	const U8  type;
	// const void* value;
	U8 (*get)(ShellSession&, C8*);
	U8 (*set)(ShellSession&, const C8*);
} DeviceParameter;

// Define a structure to hold the command-function mapping
typedef const struct {
	const C8* command;
	void (*function)(ShellSession&, const C8*);
} CommandEntry;

U8 getDeviceParameterIdByName(const C8* paramName);
#define AssignResult(session,args,c_str) do { \
	const size_t assignCapacity = CMD_LEN - strlen((session).command); \
	if (assignCapacity > 0) { \
		strncpy((args), (c_str), assignCapacity - 1); \
		(args)[assignCapacity - 1] = Null_; \
	} \
} while (0)
