#pragma once

namespace coop
{
    // All hook addresses target one build: Steam Game.exe 1.2,
    // SHA-256 303eb95ee2de3433511ce0cb518921dcb96b62b0f64ebfcc436723ff5083f298.
    // The full hash is checked by the launcher; in-process we compare cheap PE header fields.
    bool IsSupportedGameBuild();
}
