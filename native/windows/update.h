#pragma once

#include <functional>
#include <string>

#include "update_feed.h"

namespace ss {

extern const char* kFeed; // the release the installers are published on

struct UpdateInfo {
  std::string version;
  std::string url;
  std::string sha256; // of the installer (empty: the release does not say it)
};

/** Blocking (a worker thread): is there a newer version (then `out`), is this the newest – or could it not be checked. */
feed::State checkForUpdate(const std::string& current, UpdateInfo& out);
/** Blocking: downloads the installer and, if it arrived whole, starts it silently; the app should then quit. */
bool downloadAndInstall(const UpdateInfo& info, const std::function<void(int percent)>& progress);

}  // namespace ss
