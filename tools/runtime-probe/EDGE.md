# Edge probe

"Fast head-turn compensation" (`docs/EDGE_LEAD.md`) wants to hand over pictures that are two degrees wider than the display at both
sides, with soft sides, and turned a few degrees ahead of the head. Whether the Pimax compositor takes a picture that is
**both wider and turned** decides about the wider sides (`edge_rim`, `dcsvr_edge_rim`). This probe asks it. If the answer
is no, the option goes without them.

## Run it

```powershell
pwsh -NoProfile -File tools\runtime-probe\run-edge-probe.ps1
```

The headset stands in a lit room, DCS is closed, the folder is built (`build.bat`). The run takes about a minute, and one
more where Pimax has to start first. The script starts Pimax if needed, sets the headset's screen saver to off, restarts
the headset only if its display sleeps, waits where the runtime refuses sessions, and puts everything back: screen saver,
mirror keys, Pimax closed if it was closed. Closed means, as after the other runs here, that the `PiServiceLauncher`
service is stopped too, or it starts the rest again; its start type stays Automatic. The script asks for the quiet lock
first, because a build beside it spoils the times.

Captures and report go to `artifacts\runtime-probe\edge\<time>`; the report is `edge.txt`. The last lines say it:

| Line | Passes when |
|---|---|
| 1 lines beyond today's edge | every line the panel can show is there, at most 0.5 degrees off its place, at 3, 5 and 7 degrees |
| 2 no black at 5 degrees | the wider picture leaves no black where it must reach, and today's picture, as a check, does |
| 3 no coloured line | no place where red, green and blue differ on flat grey in a third of the rows |
| 4 compositor's time | the picture with the 2 degree rim costs at most 0.05 ms more a refresh than today's |
| aside | the other design: a small soft picture below today's. Its time (of interest up to 0.15 ms) and its border |

Exit code 0: all pass. 1: one fails. 2: no verdict, and the line says why. The report also says whether the runtime cuts
a picture at its own field of view, offers a hidden mesh, says that the field of view may change, or refused frames.

## How it works

- `probe_run --edge` (`edge_run.h`) shows grey pictures with a lattice of dots. Beyond today's edge stands a bright line
  at every degree, with its number, and the grey gets a step darker behind each. So the two greys beside a line say which
  line it is, wherever it lands (`edge_pattern.h`).
- It hands them over turned by 0, 3, 5 and 7 degrees to both sides. Only the orientation changes; the places of the eyes
  are the runtime's own numbers, bit for bit. It reads the compositor's screen mirror: distorted, after reprojection.
- `probe_edge` learns the lens from the dots of the picture at rest (`edge_lens.h`) and the fade at the panel's border from
  a flat grey one, and then says for every pixel which place of the picture it shows (`edge_read.h`).
- The compositor's time is Windows' own count of the graphics card's time for `pi_server` (`gpu_time.h`). Today's picture,
  the wider one and the two layers take turns in short blocks, eight rounds or up to sixteen while the answer is still
  blurred, while a steady load of 4 ms holds the clocks up. The mirrors are off then. A round counts only if its blocks ran
  at the same clock, and the verdict needs the difference to be clear of twice its uncertainty.

The panel hides the last one or two degrees of today's picture. So at rest nothing beyond the edge can be seen, and at 3
degrees nothing at the temples: that is no fault. Corners above and below that even a right picture cannot reach are
given as a share and not judged.

## Without a headset

`test-edge-probe.ps1` runs the same programs over `fake_runtime.cpp`, a stand-in for the runtime and its compositor with
a lens like the headset's. It does it once right and once with each fault: cuts the picture, turns it too little, leaves a
coloured line, does not track, sleeps, refuses the session, has no mirror. Then it checks the verdict on written times.
What it cannot prove is that Pimax behaves like the stand-in; the probe is there to find that out.
