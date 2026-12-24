#pragma once

namespace coop::multi_instance
{
    // Lets several game instances run at once (two players testing on one PC):
    // the game quits when its named mutex already exists, so each process gets its own name.
    bool InstallHooks();
}
