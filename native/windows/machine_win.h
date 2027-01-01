// What this PC can do around its own start, as Windows and its firmware tell it (read only, nothing is switched on or started by
// it), and its restart – the way the Start menu does it: no program is ended by force. For the engine (core/power.h) and for the
// app's own „Kompatibilitás ellenőrzése”.
#pragma once

#include <functional>
#include <memory>
#include <string>

#include "firmware_desk.h"
#include "json.h"
#include "power.h"

namespace machine {

/** Looked up now (common/power_rules.h: facts). May take seconds: not for the window's thread. `service`: running, stopped or
 *  none; `desk`: what the service can add to it (null: nothing). */
ss::Json facts(const std::string& service, desk::Client* desk);

/** For the exchange of the always-available agent. */
ss::power::Machine here(std::function<std::string()> service, std::shared_ptr<desk::Client> desk);

}  // namespace machine
