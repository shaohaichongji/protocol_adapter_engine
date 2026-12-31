#include <pae/version.h>

int HeaderVersionCompiles() {
  return !pae::kPublicApiVersion.empty() && pae::LibraryVersion() == pae::kPublicApiVersion ? 0 : 1;
}
