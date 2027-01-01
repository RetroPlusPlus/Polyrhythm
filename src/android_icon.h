#pragma once

// The launcher's icon on Android for a program that declares named icons (retropp_add_program's ALTERNATE_ICONS). The
// manifest gives every icon an activity alias with the launcher filter — <package>.ProgramIcon for the program's own,
// <package>.ProgramIcon_<name> for each named icon — and the launcher shows the one that is enabled. Every alias
// starts the program's activity through a launch activity that finishes at once, so the task the program runs in is
// the activity's own and keeps running while the aliases change. Android keeps the enabled alias across launches and a
// reinstall.

#if defined(__ANDROID__)

#include <string>
#include <vector>

namespace retropp::detail {

// The program's named icons, in the manifest's order, the program's own not among them: read from the package manager
// once, a disabled alias included. Empty for a program that declares none, and, with the reason logged, when Android
// refuses the read.
[[nodiscard]] const std::vector<std::string>& androidIconNames() noexcept;

// The named icon whose alias is enabled, read from the package manager; empty while the program's own shows.
[[nodiscard]] std::string androidShownIcon() noexcept;

// Shows the icon named `name`, the empty name the program's own, where the icon named `shown` shows now: enables its
// alias, then disables shown's, both without stopping the program, and sets the task's card among the recent apps to
// it (androidTaskIcon). False, with Android's reason logged and nothing changed, when Android refuses the switch.
[[nodiscard]] bool androidIcon(const std::string& name, const std::string& shown) noexcept;

// Sets the icon of the task's card among the recent apps to the named icon's launcher icon, or, for the empty name,
// back to the program's own. A refusal is logged with Android's reason.
void androidTaskIcon(const std::string& name) noexcept;

}  // namespace retropp::detail

#endif  // __ANDROID__
