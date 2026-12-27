// PowerSaving variant
// Packet filter engine - used only when built with -D PACKET_FILTER=1
#pragma once

#if PACKET_FILTER

#include "FilterRule.h"

// ---------------------------------------------------------------------------
// Parse errors
// ---------------------------------------------------------------------------

enum class FilterParseError : uint8_t {
    OK = 0,
    UNKNOWN_COMMAND,
    UNKNOWN_ACTION,
    UNKNOWN_FIELD,
    UNKNOWN_OP,
    UNKNOWN_VALUE,
    MISSING_TOKEN,
    INVALID_RULE_ID,
    INVALID_HEX,
    TOO_MANY_HASHES,
    HASH_SIZE_MISMATCH,
    UNKNOWN_MODE,
    AND_PATH_NOT_ALLOWED,
    AND_DUPLICATE_FIELD,
    AND_CHANNEL_NOT_ALLOWED,
    TOO_MANY_CHANNELS,
    INVALID_PROFILE,
    TOO_MANY_SOURCES,
    SCOPE_NAME_TOO_LONG,
    TRAILING_TEXT,          // unparsed text left after a complete rule
    TOO_MANY_AND,           // more than one scalar AND condition
    TOO_MANY_SCOPES,        // more than one scope in a rule
    EXTRA_ARGUMENT,         // unparsed text left after a command other than add
    OP_NOT_ALLOWED,         // gt/lt on a hash list (path, channel)
};

// ---------------------------------------------------------------------------
// Commands
// ---------------------------------------------------------------------------

enum class FilterCommand : uint8_t {
    ADD,
    DEL,
    LIST,
    DISABLE,
    ENABLE,
    CLEAR,
    MODE,
    SET_PROFILE,
    GET_PROFILE,
    CONFIRM,        // save a remote change that is waiting for confirmation
    EDIT,           // replace a rule in place: keeps its id and enabled state
};

// ---------------------------------------------------------------------------
// Parse result
// ---------------------------------------------------------------------------

struct FilterParseResult {
    FilterParseError error;
    FilterCommand    command;
    FilterRule       rule;
    uint8_t          rule_id;
    FilterMode       mode;
    uint8_t          target_profile;
};

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------

FilterParseResult parseFilterCommand(const char* input);
const char* filterParseErrorStr(FilterParseError err);

#endif // PACKET_FILTER
