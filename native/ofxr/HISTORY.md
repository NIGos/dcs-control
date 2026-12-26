# OFXR: where an old patch number went

Until December 2026 DCS Control's changes to the OFXR fork were 211 patch files, `patches/ofxr-djules75/0001` to `0293`,
applied in order to the pinned checkout. They are now the files of [source](source), and each patch is one commit of this
folder's history. Comments, documents, flight scripts and the settings file still name patches by number ("OFXR 0258",
"fork patch 0227"). To find one:

- `git log --grep "OFXR 0258"` finds its commit; the message holds the text from the head of the patch, `git show` the change.
- `git blame native/ofxr/source/<file>` names the patch each line came from.
- The patch files themselves: `git show archive/2026-12-25/before-cleanup:patches/ofxr-djules75/<name>.patch`.

A change made after that has no number: it is an ordinary commit on [source](source). Numbers missing here were never
used, except 0237 (went in as 0247) and 0238 to 0240, which are on research branches. To bring in a patch from such a
branch, or from somebody's pull request: make a branch at the commit of the number it was made after, there
`git apply --index --directory=native/ofxr/source <file>`, commit, and merge that branch. Git then has both sides'
common ancestor, which a patch against a later state does not.

## Diagnostic panel

| No. | What | Date | Commit |
|---|---|---|---|
| 0001 | dcsvr diagnostic overlay | 2026-10-06 | 08cfb668 |
| 0013 | diagnostic engine line | 2026-10-11 | ed1d96aa |
| 0014 | diagnostic engine count | 2026-10-11 | 5c91e588 |
| 0015 | diagnostic pupil line | 2026-10-11 | b98ca1d8 |
| 0017 | diagnostic depth boost | 2026-10-14 | 33b21e36 |
| 0018 | diagnostic ipd periphery | 2026-10-14 | c53af9b3 |
| 0019 | panel only cleanup | 2026-10-14 | 181a54f7 |
| 0020 | periphery starting | 2026-10-14 | ced8e2ca |
| 0021 | engine opt label | 2026-10-14 | ac0b16a3 |
| 0022 | depth scene source | 2026-10-14 | e4b705a3 |
| 0023 | far depth line | 2026-10-14 | 92f87155 |
| 0024 | far depth status | 2026-10-14 | 36b3c913 |
| 0025 | dual camera line | 2026-10-14 | ac45c167 |
| 0026 | dual camera in depth line | 2026-10-15 | a88be80f |
| 0027 | dual camera short warning | 2026-10-15 | 76c4267e |
| 0028 | perception only no cockpit bits | 2026-10-20 | 0e1da444 |
| 0076 | diagnostic panel position | 2026-11-14 | ebf002ce |
| 0077 | overlay quad views placement | 2026-11-15 | a826281b |
| 0273 | dlss5 without status | 2026-12-22 | 1d602f76 |

## Latency and pacing

| No. | What | Date | Commit |
|---|---|---|---|
| 0003 | latency | 2026-10-06 | 4b6328ee |
| 0004 | latency live fixes | 2026-10-06 | 36b56b2c |
| 0005 | adaptive hitch episodes | 2026-10-06 | 85e2a542 |
| 0006 | late submissions skip bridge copies history | 2026-10-06 | abaab651 |
| 0007 | throughput triple deep probe binding queue vram | 2026-10-06 | bb4b9c01 |
| 0009 | scene change deep triple skip off probe evidence | 2026-10-06 | 7cebf6d4 |
| 0016 | review fixes | 2026-10-11 | 104f0cf1 |
| 0050 | pipelined deep hold | 2026-10-20 | 0c9899ed |
| 0078 | leader lead blocking end frame | 2026-11-15 | 0a6cb78e |
| 0081 | release offset guard | 2026-11-15 | 2bde6180 |
| 0082 | leader lead scene change | 2026-11-16 | 92d4a5c6 |
| 0083 | leader lead fixed 2x limit comment | 2026-11-16 | 27980f35 |
| 0084 | release offset guard buffer limit comment | 2026-11-16 | 02f8b40a |
| 0131 | leader lead fixed 2x own fence | 2026-11-28 | 809bb1cc |
| 0133 | leader lead fixed key | 2026-11-29 | 33c9736b |
| 0138 | steady 2x presenter deadline | 2026-11-29 | 2f113f5e |
| 0140 | overnight review live poll overlay lock fence helper | 2026-12-01 | cb7b2f47 |
| 0151 | skip queue waits already reached | 2026-12-07 | 9d99a183 |
| 0155 | optical flow gate wait once | 2026-12-07 | d03d9d50 |
| 0225 | fence waits and late frames | 2026-12-12 | f3002190 |
| 0226 | audit fence waits heartbeat live marker | 2026-12-12 | 55a75c24 |
| 0234 | bridge busy destroy gate recheck presenter period | 2026-12-13 | 5db83351 |
| 0235 | no timestamp list between the eyes | 2026-12-14 | 8bf92602 |
| 0236 | skipped release is no read | 2026-12-15 | acc2c862 |
| 0241 | buffer beside panels | 2026-12-17 | 5ba6054b |
| 0247 | release offset unfit | 2026-12-21 | 9c5ab5c3 |
| 0257 | triple depth keep | 2026-12-25 | 87428858 |
| 0262 | presenter priority | 2026-12-22 | 7365aef4 |
| 0286 | late images bound | 2026-12-24 | ef1f5764 |
| 0290 | fixed period held over a miss | 2026-12-25 | 2b21afd2 |
| 0291 | hold keeps working beside panels | 2026-12-25 | acc1671e |
| 0292 | steamvr compositor pacing | 2026-12-25 | a278706a |

## Bridge swapchains memory

| No. | What | Date | Commit |
|---|---|---|---|
| 0002 | d3d11 bridge skip unsubmitted copies | 2026-10-06 | cbf1c19d |
| 0008 | lazy runtime swapchains history in place visibility mask probe flap | 2026-10-06 | 0d7594b4 |
| 0012 | composition and submission performance | 2026-10-07 | 9580ab00 |
| 0097 | shared handle open backoff | 2026-11-23 | f1fb276b |
| 0124 | null instance probe guard | 2026-11-25 | 3a421058 |
| 0142 | lazy reclaim while idle destroy log | 2026-12-03 | 9bd4a563 |
| 0180 | vram registry lazy evict residency priority | 2026-12-07 | edf6672f |
| 0213 | lazy resident failure registry session | 2026-12-08 | 7480c7f2 |
| 0263 | refused frame goes on | 2026-12-22 | b424e867 |
| 0265 | refused frames empty slot | 2026-12-22 | cca007ff |
| 0280 | refused swapchain back off | 2026-12-23 | d66d0094 |
| 0288 | live rebuild keeps the fences | 2026-12-25 | 23cf35a1 |
| 0289 | creating a swapchain does not pause | 2026-12-25 | eddd4b9f |

## Adaptive cadence

| No. | What | Date | Commit |
|---|---|---|---|
| 0032 | per frame cadence | 2026-10-20 | 100b92f0 |
| 0047 | auto cadence backoff | 2026-10-20 | 47fb5b46 |
| 0059 | cadence polish | 2026-10-21 | 3a9a18a9 |
| 0060 | cadence resync hysteresis | 2026-10-21 | cac2afd3 |
| 0061 | cadence per level offsets | 2026-10-21 | 942059e8 |
| 0062 | cadence level hold | 2026-10-21 | 47f5cd19 |
| 0067 | panel shows adaptive cadence | 2026-11-08 | 52d70257 |
| 0070 | cadence pass through preference | 2026-11-11 | 16c706a5 |
| 0071 | cadence miss tolerance give up | 2026-11-11 | c1b54376 |
| 0072 | cadence three needs work | 2026-11-11 | 8cc6f360 |
| 0073 | cadence test harness | 2026-11-11 | cff13c4a |
| 0074 | cadence rephase after one | 2026-11-11 | f36450e2 |
| 0075 | cadence review fixes | 2026-11-12 | cf29c890 |
| 0079 | cadence accountable rephase | 2026-11-15 | 1cff10a4 |
| 0098 | cadence 3x exit | 2026-11-23 | ddbfb803 |
| 0102 | cadence 3x exit settle after one | 2026-11-24 | 66884cb1 |
| 0134 | load proof cadence and shrink tests | 2026-11-29 | e2159d81 |
| 0135 | cadence one deadline through told frames | 2026-11-29 | 43502321 |
| 0136 | scene scenarios load proof | 2026-11-29 | 7bd8a12c |
| 0139 | cadence idle pause close load proof | 2026-11-29 | 5661378c |
| 0160 | free cadence | 2026-12-07 | e801808d |
| 0210 | free cadence slots | 2026-12-08 | 839460cf |
| 0212 | free cadence lates while active | 2026-12-08 | ddab0351 |
| 0219 | free cadence own time | 2026-12-10 | c29f2429 |
| 0220 | free cadence live switch | 2026-12-11 | b38baf2f |
| 0222 | free cadence own wait | 2026-12-11 | a372bf30 |
| 0223 | free cadence two periods | 2026-12-11 | c2ba71c3 |
| 0231 | test free cadence light shorter heavy stretch | 2026-12-25 | 35a1e275 |
| 0275 | gpu time once per pair | 2026-12-22 | be347e02 |

## Image quality

| No. | What | Date | Commit |
|---|---|---|---|
| 0010 | smooth mouse cursor | 2026-10-06 | 69aa52f7 |
| 0011 | cockpit cursor spot vram log | 2026-10-07 | 3e37cde0 |
| 0029 | depth shrink bounded waits measured interpolation | 2026-10-20 | 7b563155 |
| 0030 | moving edges occlusion choice | 2026-10-20 | 9699f41f |
| 0033 | fast composition still tiles | 2026-10-20 | dad5e568 |
| 0034 | parallax gate lazy synthetic slot focus edge | 2026-10-20 | 44bb8de2 |
| 0037 | content time fraction | 2026-10-20 | c1fe7cca |
| 0039 | slot content time | 2026-10-20 | d0588724 |
| 0104 | fg quality options | 2026-11-25 | 4c195555 |
| 0105 | fg quality tests | 2026-11-25 | 8ae46652 |
| 0123 | live quality no unused arming | 2026-11-25 | d54d998b |
| 0125 | extras pipelines in background | 2026-11-25 | 36a15557 |
| 0260 | nvidia flow input fill | 2026-12-22 | 58bd31e1 |
| 0261 | fidelityfx flow input srgb | 2026-12-22 | d043d679 |
| 0266 | synthetic draw barriers | 2026-12-22 | e7de9e26 |
| 0267 | fidelityfx seed once | 2026-12-22 | 5f217544 |
| 0268 | fidelityfx later prime states | 2026-12-22 | 2bbda6f4 |
| 0276 | flow fence per eye | 2026-12-22 | 3ea7382b |

## Engine contracts

| No. | What | Date | Commit |
|---|---|---|---|
| 0031 | cockpit mask | 2026-10-20 | 22587e4c |
| 0035 | cockpit depth | 2026-10-20 | bc6d1b95 |
| 0036 | dcs motion vectors | 2026-10-20 | 2cea4382 |
| 0038 | parallel eye synthesis | 2026-10-20 | 7603e399 |
| 0040 | bugfix round | 2026-10-20 | dbe14a04 |
| 0041 | consumer release robustness | 2026-10-20 | 9cdcd8cb |
| 0042 | older patch fixes | 2026-10-20 | 8e6630c7 |
| 0043 | retire all sets | 2026-10-20 | 483bea68 |
| 0044 | keep sets while inactive | 2026-10-20 | 80e2e6ea |
| 0045 | regression fixes | 2026-10-20 | e1efd981 |
| 0049 | hud symbology | 2026-10-20 | 3876dd29 |
| 0053 | hud capture | 2026-10-20 | ba7c556b |
| 0054 | hud symbology followups | 2026-10-20 | 1d089521 |
| 0055 | hud clean copy vram | 2026-10-20 | ad28a05a |
| 0056 | hud restore log | 2026-10-20 | fa2bf4b6 |
| 0057 | cleanup | 2026-10-21 | 0502f19f |
| 0058 | symbology contract resync | 2026-10-21 | b7c5713f |
| 0063 | review fixes | 2026-10-21 | 43d122e9 |
| 0064 | symbology contract comments | 2026-10-21 | dc61798d |
| 0068 | test documented parallel eye state | 2026-11-08 | ecd230a1 |
| 0127 | motion contract r4 | 2026-11-25 | f42f4cf8 |
| 0128 | focus motion consumer | 2026-11-26 | e1a3b6ed |
| 0130 | aircraft cover | 2026-11-26 | d8775103 |
| 0132 | cockpit tangents pupil shift relabel | 2026-11-29 | 1275df59 |
| 0137 | far depth msaa | 2026-11-29 | d24ae7cc |
| 0190 | frame contract reader | 2026-12-07 | 770e7ee9 |
| 0215 | frame contract runs and sources | 2026-12-08 | 3f076ca3 |
| 0221 | frame contract revision 2 | 2026-12-11 | 5ee78b3b |
| 0272 | motion hold logged | 2026-12-22 | d5f8edd6 |
| 0282 | monocle rim | 2026-12-24 | 21f4a08e |

## Foveated layers

| No. | What | Date | Commit |
|---|---|---|---|
| 0080 | foveated frame generation | 2026-11-15 | 9628e64d |
| 0085 | foveated arming pending thread | 2026-11-16 | 7da3c3e7 |
| 0086 | two layer tests runtime queue and arming | 2026-11-16 | 4e77fa89 |
| 0087 | cursor follow mouse | 2026-11-16 | 0cfaf9cf |
| 0088 | cursor two layers | 2026-11-16 | 051c7b8b |
| 0089 | foveated periphery role by blend flag | 2026-11-16 | 535121c2 |
| 0090 | presenter start resets image log pruning cursor limits | 2026-11-16 | b86657e0 |
| 0092 | foveated premultiplied focus colour | 2026-11-22 | 71041a00 |
| 0094 | foveated periphery role opaque focus | 2026-11-22 | d44898d9 |
| 0096 | test arming single and presenter stall | 2026-11-23 | 27e0c88b |
| 0099 | foveated single layer | 2026-11-23 | 53d0be56 |
| 0100 | foveated composer refusals test | 2026-11-24 | 2ce154c8 |
| 0101 | foveated single layer passing refusals | 2026-11-24 | 4f68e182 |
| 0103 | foveated composed size finite | 2026-11-24 | 193ab781 |
| 0141 | sharp composition | 2026-12-03 | 93ce344f |
| 0258 | private ring textures | 2026-12-25 | 981b423e |
| 0269 | rebuilt cursor and masks | 2026-12-22 | 3f09eda5 |
| 0270 | second slot texture again | 2026-12-22 | d3a1b666 |
| 0271 | composer source states | 2026-12-22 | 84afe3ab |
| 0277 | composed ring textures | 2026-12-23 | 29ba6f2e |
| 0278 | current in place | 2026-12-23 | 4be979d7 |
| 0279 | composed image waited again | 2026-12-23 | aa377992 |
| 0281 | second slot image count again | 2026-12-23 | de60c1de |
| 0287 | composed size both eyes | 2026-12-25 | 14beccb3 |

## Busy frames

| No. | What | Date | Commit |
|---|---|---|---|
| 0145 | pair busy diagnostic bounded wait | 2026-12-05 | b43ad75c |
| 0146 | busy frame prime private | 2026-12-05 | 16a6c6e8 |
| 0217 | busy fence watch retire off thread | 2026-12-09 | a8fbf2cb |
| 0255 | refused prime diagnostic | 2026-12-21 | 68ffffc3 |
| 0256 | refused frame waits | 2026-12-21 | a3fa60a9 |
| 0264 | busy waits see source read | 2026-12-22 | b20ff196 |

## Helmet symbols

| No. | What | Date | Commit |
|---|---|---|---|
| 0230 | helmet symbols head locked | 2026-12-25 | 089e05d2 |
| 0242 | helmet pair and comparison | 2026-12-17 | f8947334 |
| 0243 | helmet view probe | 2026-12-18 | b55326f8 |
| 0244 | helmet view continuity | 2026-12-18 | 63001c94 |
| 0245 | helmet panel names | 2026-12-18 | 063a7ff3 |
| 0246 | helmet memory fallback | 2026-12-19 | dc5a5a0f |
| 0274 | helmet triple head turn | 2026-12-22 | b64397dd |

## Keys and live settings

| No. | What | Date | Commit |
|---|---|---|---|
| 0066 | live flow keys | 2026-10-26 | e35d3400 |
| 0227 | joystick button keys | 2026-12-13 | f2e6a68d |
| 0228 | fg mode key native | 2026-12-13 | 27ddb8be |
| 0229 | panel names parts turned off | 2026-12-25 | 6c246a8a |
| 0232 | fg key stall retry panel lines | 2026-12-13 | 2951436d |
| 0283 | live options by name | 2026-12-24 | a5c5fd50 |

## Logs and measurement

| No. | What | Date | Commit |
|---|---|---|---|
| 0046 | flight log rotation | 2026-10-20 | 967ceba9 |
| 0048 | frame records | 2026-10-20 | 8da1a921 |
| 0051 | async flight logger | 2026-10-20 | f2390615 |
| 0065 | logger close at teardown | 2026-10-21 | c5edc1af |
| 0069 | panel shows warmup percent | 2026-11-11 | d0f5ccf3 |
| 0093 | submission trace | 2026-11-22 | 2f9a7774 |
| 0095 | live diag vram | 2026-11-22 | 79fb9029 |
| 0129 | fg diag dump | 2026-11-26 | eda0ce6a |
| 0143 | cockpit mask miss diagnostic | 2026-12-04 | 892a0a32 |
| 0147 | osd synthetic after snapshot time | 2026-12-06 | afa145c9 |
| 0148 | gpu bracket only when sampler stale | 2026-12-07 | 4b24884a |
| 0149 | overlay ini from live watcher | 2026-12-07 | 623df9e6 |
| 0150 | join probe behind diagnostic key | 2026-12-07 | 007af72b |
| 0152 | flight log format on writer | 2026-12-07 | d612fd51 |
| 0153 | vram sampled only with consumer | 2026-12-07 | a289565e |
| 0154 | flight log writer sleeps until due | 2026-12-07 | dbef9d44 |
| 0156 | copy gpu timers | 2026-12-07 | 64399028 |
| 0157 | frame multiplier ini from live watcher | 2026-12-07 | 5943b02d |
| 0214 | copy timers harvest at end frame | 2026-12-08 | 122daa3e |
| 0216 | submission trace switch from live watcher | 2026-12-09 | 3bb14ed4 |
| 0224 | pose drift diagnostic | 2026-12-11 | a4dd6e87 |
| 0284 | stall note | 2026-12-24 | 3449dd11 |
| 0285 | stall note instance | 2026-12-24 | c8598c4a |

## Test labels

| No. | What | Date | Commit |
|---|---|---|---|
| 0091 | test labels pacing and alone | 2026-11-16 | 2058ace4 |
| 0218 | test labels alone wall clock verdicts | 2026-12-09 | fe4a11e0 |
| 0233 | test warp waits and 1x window | 2026-12-13 | 3482889c |
| 0293 | tests that measure pacing run alone | 2026-12-25 | a6114b0f |
