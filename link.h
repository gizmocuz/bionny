// Messages between a slave and the master.
//
// A slave posts to http://<master>/node, the master answers. Both are signed with
// the device password (HMAC-SHA256), so that others on the network can neither
// fake readings nor order a measurement. They are not encrypted.
//
// Request: {"v", "id", "name", "nonce", "own", "button", "press", "busy",
//           "result"}
//   nonce   the one from the master's last answer: old requests do not count
//   own     new for every request, so that an old answer does not count
//   button  "read" or "bp" when asked for on the slave's page; press tells one
//           press from the next
//   busy    the task of a reading under way
//   result  {"task", "kind", "ok", "rssi", "age", "reading"} of a finished task
// Answer: {"v", "nonce", "ack", "task": {"id", "kind", "bp"}, "time", "tz", "band"}
//   A request with an unknown nonce is answered with status 409 and only the
//   nonce to use.
#pragma once

#include <Arduino.h>

static const int LINK_VERSION = 1;
static const char *const LINK_PATH = "/node";
static const char *const LINK_HEADER = "X-Bionny-Auth";
static const size_t LINK_LONGEST = 2048;  // longest message, in bytes

// The signature of a request, as 64 hex digits.
String linkSignRequest(const String &key, const String &body);
// The signature of the answer to the request with that signature.
String linkSignAnswer(const String &key, const String &requestSignature, const String &body);
// Compares without telling by its duration where two signatures differ.
bool linkSame(const String &a, const String &b);
