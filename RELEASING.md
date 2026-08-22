# Releasing APSIS

Every version gets **three things**: its own branch, its own tag, and its own
GitHub release — plus a CHANGELOG.md section. Nothing ships off `master` without
all four.

## The flow (cut a release)

1. **Green tree check.** Full clean device build (zero warnings) and the host
   suite (`make -f Makefile.host test`) pass. Never cut from red.
2. **Branch.** Create the version branch from the release commit:
   `git branch v1.4.0` — branches are named exactly like their tag (`v1.0.0`
   … `v1.3.0` precedent). The branch is the version's permanent home: cherry-pick
   fixes land there if an old build ever needs a patch re-cut.
3. **Version bump in the release commit.** `source/sim/version.h` changes to the
   new version IN THE SAME COMMIT as the CHANGELOG cut ("bump in the same commit
   that cuts the release" rule).
4. **CHANGELOG.** Move the `[Unreleased]` bullets under `## [X.Y.Z] — <date>`,
   leaving a fresh empty `[Unreleased]` above. Every version has a section —
   no exceptions, even for tiny patches.
5. **Commit** `chore(release): cut as X.Y.Z`.
6. **Tag** `git tag vX.Y.Z` and **build assets**: CIA via `tools/make_cia.sh`,
   `.3dsx` from the plain build.
7. **QR codes** via `tools/gen_qr.py`, pointing at THIS release's download URL
   (`https://github.com/stevenjc2009-byte/apsis/releases/download/vX.Y.Z/apsis.cia`)
   — the QR is what FBI Remote Install scans, so it must encode this cut, not
   the previous one.
8. **Push both refs**: `git push origin master && git push origin vX.Y.Z`.
9. **GitHub release**: `gh release create vX.Y.Z apsis.cia apsis.3dsx <qr.png>`
   with notes generated from that version's CHANGELOG section (headline,
   highlights, install instructions, known-unverified list).

## Gotcha: branch names equal tag names

Because branches and tags share names (`v1.1.0` is both), plain refspecs are
ambiguous — `git push origin v1.1.0` fails with "matches more than one". Always
disambiguate:

```
git push origin refs/heads/v1.1.0:refs/heads/v1.1.0   # the BRANCH
git push origin refs/tags/v1.1.0:refs/tags/v1.1.0     # the TAG
```

## Retroactive coverage

All six releases (v1.0.0 → v1.3.0) have branches on origin; each branch points
at its tag's commit.
