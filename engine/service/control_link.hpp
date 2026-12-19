// The service's control link to argus-service, the program that runs it (protocol/README.md): JSON lines over a socket
// the service passes as a file descriptor (--control <fd>). Each ask ({"id", "op", ...}) is answered with its id
// ({"id", "answer"} or {"id", "error"}): at once, in order, or for work, when the work is over (Reply). The pilot's own
// log lines go to the service as events
// ({"event": "log", "line"}) through a queue of at most QueueLongest lines, so a service slow to read never holds up
// the pilot: lines past it are counted and said in one {"event": "dropped", "lines"}. Answers are never dropped.
#pragma once

#include "service_state.hpp"

#include <functional>
#include <optional>

namespace hades::pilot::service::link {

inline constexpr int ProtocolVersion = 3;
inline constexpr size_t QueueLongest = 1000;

// The answer to an operation other than hello; it throws, with the reason, to refuse one or when it fails. None means
// it is answered later, with Reply.
using Handler = std::function<std::optional<Json>(const std::string &op, const Json &ask)>;

// The whole answer line's object to one ask: hello answered here, the rest by handle; none when it is answered later.
std::optional<Json> Answer(const Json &ask, const Handler &handle);

// A later answer to the ask of that id, or its refusal.
void Reply(const Json &id, const Json &answer);
void Refuse(const Json &id, const std::string &why);

// Starts the link on fd: a thread reading and answering asks, and one writing. Once a process.
void Start(int fd, Handler handle);

}  // namespace hades::pilot::service::link
