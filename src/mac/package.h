// Opening .w98 packages from Finder, the Dock and by dropping them on the library.
#pragma once
#include "mac.h"
#include "pack/meta.h"
#include <functional>

namespace mac {

// play: opened from Finder or the Dock. Otherwise chosen or dropped, to be added to the library.
using OpenFn = std::function<void(const std::string& path, bool play)>;

// Sets the receiver of opened packages.
void pkg_listen(OpenFn fn);
// Queues or delivers documents (from application:openURLs:).
void pkg_open(NSArray<NSURL*>* urls);
// While the library is not ready, opened documents wait. Setting ready delivers a waiting one; true if it did.
bool pkg_ready(bool ready);
// Makes the window accept dropped packages.
void pkg_accept_drops(NSWindow* w);
NSDragOperation pkg_drag(id<NSDraggingInfo> d);  // forward from the window delegate
bool pkg_drop(id<NSDraggingInfo> d);
// File chooser for a package.
void pkg_choose(NSWindow* w);
// Reads the package; shows an alert and returns false if it cannot be played.
bool pkg_read(const std::string& path, PackMeta& m);
// Log name for a child started with this argument.
std::string pkg_log_id(const std::string& arg);
// Test hook: W98_LAUNCHER_HIDDEN keeps every window off screen.
bool pkg_hidden();
// Test hook: performs a drop on the window through its drag-and-drop delegate.
bool pkg_test_drop(NSWindow* w, const std::string& path);

}  // namespace mac
