# DCS CPU Opt

Native Windows component for the experimental CPU options in DCS Control. Original implementation by Rolln-dev, imported from commit cd757f46a8ea27ee478cd4301925ebaadf0a158d of Rolln-dev/dcs-cpu-opt with the author's permission in DCS Control issue #36, comment 7207568431.

DCS Control writes the configuration next to the component and loads it through its Saved Games hook. Each optimization is off by default and applies at the next DCS start. The native log is written next to the component. The upstream libdeflate copyright and MIT license are in THIRD_PARTY_NOTICES.txt and third_party/libdeflate/COPYING.

The audio hooks check the PE identity of the validated DCS Steam DLLs (2.9.32.30490 and 2.9.33.31054) before checking their signatures. The terrain and route hooks replace a DCS function, so they check the function itself: found by signature (two matches refuse), extent from .pdata, a hash of every byte except relocated displacements, and what those displacements point at (constants, scratch globals, the sqrt import, the set-insert callee). That accepts DCS 2.9.33.31054 and any later build whose two functions are unchanged; 2.9.32.30490 is also accepted by its PE identity, the original check. The AMD pacer checks the complete wait-loop signature. Decompression checks the three imports and falls back to DCS's decoder for unsupported streams. DCS Control prevents its integrated version from loading next to the standalone Saved Games hook.

Inline hooks use the same coordinated code writer as DcsQvCull. If the writer cannot safely install a hook, DCS keeps its original routine. Terrain and ground-route searches read the current game data at each call, so in-place edits are visible.
