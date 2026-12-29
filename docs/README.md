# rollnw documentation

Start with [the client](../tools/client/README.md) to play or edit modules,
[the server](../tools/server/README.md) to host a local session, or
[Smalls](../lib/nw/smalls/docs/index.md) to write game rules.

- [Build and test rollnw](build.md)
- [Inspect a model](../tools/mudl/README.md)
- [Use the C++ library](../lib/nw/README.md)
- [Check a release](releases.md)

## Preview the documentation

The [published site](https://jd28.github.io/rollnw/) uses the Markdown
files listed in [docs.toml](../docs.toml). From a checkout with Python
3.11 or newer and an active virtual environment, run these commands.

```sh
python -m pip install -r tools/docs/requirements.txt
python tools/docs/test_build_site.py
python tools/docs/build_site.py
```

Open `build/docs/site/index.html`. The builder replaces the output directory
on each run. The CMake option `ROLLNW_BUILD_DOCS=ON` also adds a `docs` target.

## Write a guide

Put the first useful action near the top, show what success looks like and
give the next step a descriptive link. Keep longer examples and test setups
in a linked reference. Include text instructions alongside images and name
the action as well as its default shortcut.

Keep guides with the code they describe. Register pages in [the manifest](../docs.toml)
in navigation order. Use relative Markdown links so they work both in
the checkout and on the site.
