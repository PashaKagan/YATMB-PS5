# Listing the PS5 port in RecompStore (and other PS5 catalogs)

What RecompStore (elripalda/RecompStore) needs, read from its source (`app/src/store_catalog.cpp`,
`store_engine.cpp`) and the PS5 homebrew catalog's rules (darkxex/ps5-homebrew-catalog `docs/submitting.md`):

1. **A public GitHub repository with a license.** This one is GPL-3.0 (`LICENSE`), with Pit Stop's MIT code
   marked (`ps5/builder/LICENSE-pitstop`).
2. **A published GitHub release**, tagged `v<version>`, with one asset: `PPSA99260.zip`, the title folder at its top.
   `python ps5/builder/make_release.py --version X.Y.Z` makes it and prints its SHA-256. No game files in it.
3. **`contentVersion` raised in every release** (`sce_sys/param.json`, `XX.YYY.ZZZ`): how a console sees an update.
   `make_release.py` sets it from `--version`.
4. **A title ID nobody else uses.** PPSA99260 is free in the PS5 homebrew catalog (checked 2026-12-28). The store can
   install under another ID if a console has a clash; the builder finds its own folder either way (`/app0`'s mount).
5. **A 512x512 icon** (`ps5/icon0.png`, also `sce_sys/icon0.png`) and art for the store page (`ps5/pic0.png`).
6. **The listing** (`listing.json` here, a draft): the store's admin publishes it from the submission at
   recompstore.com/submit. Its `setup` slot is Easy Setup: the player picks their `.nup` and the store moves (or
   copies) it into the title folder, where the builder looks first; the game then reads it as `/app0/<name>.nup`, so
   it survives the store moving the title to another drive.

How the store's actions meet the port:

- **Install** unzips the release into `/data/homebrew/PPSA99260` (or extended storage). The first start is the builder.
- **Update** writes the new release over the folder. The new eboot is the new builder, so the game is rebuilt by the
  next start with the new port (the `.nup`, `exefs/`, saves and the shader cache stay).
- **Move to another drive** keeps working: paths inside the title are `/app0/...`.

Other catalogs (ProsperoStore / darkxex/ps5-homebrew-catalog): `apps/PPSA99260.json` by pull request, with the same
release asset, type `game`, and the icon URL.
