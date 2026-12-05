# app-notices

Writes `THIRD-PARTY-NOTICES.md` for a Sentinel app release, so the notices that the Apache-2.0, BSD
and MIT licenses of the bundled software ask for go with every copy of the image. It joins:

1. the app's own `LICENSING.md`, `NOTICE` and `THIRD-PARTY-NOTICES.md` (those present),
2. the `LICENSE`, `COPYING` and `NOTICE` files at the top of each git submodule of the app
   (sentinel-components and esp-idf excepted),
3. [THIRD-PARTY-NOTICES.md](../../THIRD-PARTY-NOTICES.md) and [licenses/](../../licenses/) of
   sentinel-components at the commit the action is pinned to.

In a release workflow, after the build and before the checksums:

```yaml
      - name: Third-party notices
        uses: joshuawowk/sentinel-components/tools/app-notices@<commit>
        with:
          output: build/THIRD-PARTY-NOTICES.md
```

and publish `build/THIRD-PARTY-NOTICES.md` with the images. Check out submodules first
(`submodules: true`), or their licenses are left out with a warning.

Locally, from a checkout of sentinel-components:

```sh
tools/app-notices/app_notices.sh ../my-app build/THIRD-PARTY-NOTICES.md "My App"
```
