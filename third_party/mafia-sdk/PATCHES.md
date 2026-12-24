# Local changes to mafia-sdk (Apache-2.0 section 4b)

- `Game/Input.hpp`: `GameKey()` used `zpl_zero_item` from Oakwood's zpl library; replaced with `memset` so the SDK builds standalone.
- Removed the stray `Engine/I3D_Driver.hpp~Stashed changes` backup file.
- Namespace-scope accessors (`I3DGetDriver`, `GetModelCache`, `GetIndicators`, `GetInput`, `GetTextDatabase`, `m_GetSysIconFromRes`, `GetIGraph`, `IsWindowFocused`, `GetFollowManager`, `GetKeysBuffer`, `GetEngineDikBuffer`) marked `inline`, so the headers can be included from more than one translation unit.
- `Game/C_Human.hpp`: `Do_StopAnim()` called the `Do_PlayAnim` address; now calls `Do_StopAnim` (0x57D2E0).
