# Archive

Historical records, kept as they were written. They no longer describe the app; for the current state start at the
[documentation index](../README.md). Files here are not shipped in the release package.

- [RELEASE_NOTES_0.2-0.6.md](RELEASE_NOTES_0.2-0.6.md): the release notes of 0.2.1 to 0.6.6 (October and November 2026).
- [PLAN_DCS_VR.md](PLAN_DCS_VR.md): the feasibility and development plan of October 2026 for the 0.2-0.4 previews;
  superseded by everything built since (was `docs/history/`).
- [APPROACHES.md](APPROACHES.md): the 2 October 2026 comparison of ways to combine DLSS, Quad Views and frame
  generation; the chosen route still holds, but its details are now in [LEVERS.md](../LEVERS.md) and
  [QUAD_FOCUS_ADAPTER.md](../QUAD_FOCUS_ADAPTER.md).
- [VALIDATION.md](VALIDATION.md): offline validation evidence of the 0.2-0.4 releases; today's checks are
  `scripts/test-release.ps1` and the verdict ledger [MEASUREMENTS.md](../MEASUREMENTS.md).
- [PER_EYE_PASS_DESIGN.md](PER_EYE_PASS_DESIGN.md): the design and the live gates of one geometry pass per eye (November
  2026, was `native/dcsqvcull/`). The code it names was removed on 2026-12-25 and is under the tag
  `archive/2026-12-25/before-cleanup` (58dc5e5c); a later decision starts from an F1 measurement (MEASUREMENTS W-12).
- The agent briefs (PHASE11-16) and their reports from the helmet symbols work of 2026-12-17/18 left this folder on
  2026-12-25: they are in commit eda6a1d2, `docs/archive/ihadss-evidence/` (tag `archive/2026-12-25/closed-studies`). The
  feature's state is in [IHADSS.md](../IHADSS.md); the flight images they cite stay local
  (`artifacts/ihadss-evidence/flight-1218*`).
