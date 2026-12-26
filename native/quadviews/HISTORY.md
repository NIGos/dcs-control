# Quad Views: where an old patch number went

Until December 2026 DCS Control's changes to Quad Views' own files were 55 patch files, `patches/quadviews/0001` to
`0055`. They are now the files of [source](source), and each patch is one commit of this folder's history. Comments and
documents still name them by number ("Quad Views 0049"). `git log --grep "Quad Views 0049"` finds the commit, `git blame`
the patch a line came from, `git show archive/2026-12-25/before-cleanup:patches/quadviews/<name>.patch` the file. A later
change has no number: it is an ordinary commit. The numbers of the OFXR patches are another series
([native/ofxr](../ofxr/HISTORY.md)).

## Composition and sharpening

| No. | What | Date | Commit |
|---|---|---|---|
| 0002 | stereo output multiplier | 2026-11-16 | a154e3b3 |
| 0003 | direct source views | 2026-11-16 | 56486951 |
| 0004 | focus view shape | 2026-11-16 | 588cde8f |
| 0005 | composition early out | 2026-11-16 | 39887922 |
| 0006 | cached views | 2026-11-16 | e213f4ef |
| 0007 | sharpen only what is shown | 2026-11-16 | e1b06278 |
| 0010 | sharpening taper | 2026-11-16 | 256a41f1 |
| 0011 | periphery contrast | 2026-11-16 | ffed48e2 |
| 0012 | periphery stability | 2026-11-16 | b7e9f0ff |
| 0030 | small fixes | 2026-11-22 | 692e11b2 |
| 0046 | one sharpened picture | 2026-12-23 | c5127529 |

## Focus edge and two layers

| No. | What | Date | Commit |
|---|---|---|---|
| 0017 | two layers | 2026-11-16 | 0b343124 |
| 0019 | edge match | 2026-11-20 | 8e66cb03 |
| 0021 | two layer edge match | 2026-11-21 | 5a525952 |
| 0022 | submission log | 2026-11-21 | f72aa9dd |
| 0023 | two layer alpha | 2026-11-21 | 9223926b |
| 0024 | opaque focus | 2026-11-22 | bd4d73a0 |
| 0025 | opaque focus rim | 2026-11-22 | ee76443d |
| 0027 | submission log signature | 2026-11-22 | 374f05db |
| 0028 | edge match undisplaced derivatives | 2026-11-22 | 2095f054 |
| 0031 | opaque focus wide ramp | 2026-11-22 | 0029a4eb |
| 0032 | session end releases two layer pass | 2026-11-23 | 2f0078bf |
| 0034 | opaque focus ramp width | 2026-11-23 | 0ad3301a |
| 0036 | focus fade in | 2026-11-23 | d2774f3b |
| 0037 | band match | 2026-11-23 | 36796ab4 |

## Eye tracking and focus area

| No. | What | Date | Commit |
|---|---|---|---|
| 0008 | gaze sample not finite | 2026-11-16 | 86bbbb73 |
| 0009 | eye tracked focus with frame generation | 2026-11-16 | f359d36f |
| 0014 | gaze export | 2026-11-16 | 21de7100 |
| 0018 | saccade tail lost gaze | 2026-11-20 | 541550a6 |
| 0035 | fovea temporal glide and saccade history | 2026-11-23 | 65dae22c |
| 0042 | eye tracker robustness and log text | 2026-12-01 | b558ded1 |
| 0044 | eyes of different sizes | 2026-12-17 | 1935958f |
| 0045 | focus views without a valid pose | 2026-12-22 | d6f8a27d |
| 0047 | head angle focus | 2026-12-25 | 7be6f0aa |
| 0048 | head angle centering | 2026-12-24 | 38da5748 |
| 0049 | focus distance | 2026-12-25 | aec00b76 |
| 0050 | uneven eyes one focus | 2026-12-25 | 528d08a7 |
| 0051 | right eye horizontal offset | 2026-12-25 | 73929562 |
| 0054 | focus area of its own frame | 2026-12-25 | 2eb8ab94 |
| 0055 | eye views of each frame | 2026-12-25 | f9f568b0 |

## Far depth

| No. | What | Date | Commit |
|---|---|---|---|
| 0015 | far depth | 2026-11-16 | 46b8ecca |
| 0026 | live gaze far depth | 2026-11-22 | b656abe8 |
| 0033 | far depth beep holds dll | 2026-11-23 | 3476c68b |
| 0039 | far depth boost ipd | 2026-11-29 | 078d0fa3 |
| 0041 | boost history and no localappdata | 2026-11-29 | 3a64f0f8 |
| 0043 | far depth wanted follows switch | 2026-12-14 | f09b70a3 |
| 0052 | far depth uneven eyes | 2026-12-25 | 61af5280 |

## Three views

| No. | What | Date | Commit |
|---|---|---|---|
| 0020 | three views | 2026-11-20 | 3a74a825 |
| 0029 | two layer three views periphery | 2026-11-22 | fcfe4ce5 |

## Settings paths and build

| No. | What | Date | Commit |
|---|---|---|---|
| 0001 | per process settings | 2026-11-16 | 3e20db77 |
| 0013 | build steps quoted paths | 2026-11-16 | 715e153a |
| 0016 | live settings | 2026-11-16 | 077b027b |
| 0038 | guard before instance dispatch | 2026-11-28 | 5a007e31 |
| 0040 | wide log and folder paths | 2026-11-29 | 435b0197 |
| 0053 | turbo second thread | 2026-12-25 | 123cffa1 |
