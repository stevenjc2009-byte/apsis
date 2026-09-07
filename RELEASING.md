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
10. **Discord announces itself.** Nothing to do by hand — see below, including
    the one thing at step 2 that silently switches it off.

## The Discord announcement

`.github/workflows/discord-release.yml` fires on `release: published` and posts
the release into Discord over the `DISCORD_RELEASE_WEBHOOK` repository secret
(already set on this repo). **There is nothing to paste.** It reads
`RELEASE-NOTES.md` back off the published release, drops the preamble and the
`Install` / `What has not been verified` sections, splits the rest across as many
messages as it needs, and attaches `apsis.cia`, `apsis.3dsx` and that version's
QR. Only the first message pings `@everyone`.

**The one way to break it, and it fails silently.** A `release` event runs the
copy of the workflow **at the tagged commit**, not the copy on `master`. Tags here
point at version branches (step 2), so a version branch cut before the workflow
existed does not carry it — the release publishes perfectly, the page looks
right, the secret is fine, and `gh run list` simply shows no run at all. There is
no error anywhere. So:

**Commit `.github/workflows/` onto the version branch BEFORE pushing the tag.**
Check it, every time, before step 8:

```
git ls-tree -r --name-only vX.Y.Z | grep '^\.github'
```

Empty output means the announcement will not happen. After the fact the only
remedy is the manual dispatch, which the workflow carries a `tag` input for:

```
gh workflow run discord-release.yml --repo stevenjc2009-byte/apsis -f tag=vX.Y.Z -f dry_run=false
```

`dry_run=true` builds the payload and prints it without posting — use that to
check a rewritten notes file before it reaches the channel.

Two smaller traps, neither visible by reading the post:

- **Discord's embed description limit is 4096 characters**, which a single-embed
  post would exceed; that is why the body is chunked. v1.5.0 trimmed from 7,072
  to 5,045 characters and came out as two messages of 3,862 and 1,182.
- **Links 404 until step 9 has run.** If a download URL still 404s immediately
  after publishing, that is GitHub's negative cache — re-probe with `?cb=$RANDOM`
  and fetch a sibling asset that was never missing before touching the release.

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
