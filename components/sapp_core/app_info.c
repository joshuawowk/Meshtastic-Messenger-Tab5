/* Where this firmware lives on GitHub, for Sentinel's update check. One copy, for every app.
 * SAPP_ASSET_NAME comes from CMakeLists.txt: CONFIG_SAPP_ASSET, or "<project name>.bin". */
#include "sentinel_app.h"
#include "sdkconfig.h"

SENTINEL_APP_INFO(CONFIG_SAPP_REPO_URL, SAPP_ASSET_NAME);
