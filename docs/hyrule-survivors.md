# Hyrule Survivors (the Play page's switch)

**Hyrule Survivors, *The Village and the Temple*, is made by Hyraald.** It is a fan-made expansion for Ocarina of Time: two
new Threads of Time quests through Kakariko Village and Lake Hylia, the Temple of Light, buildings to unlock, and Sheik and
Zelda to play as. His page: <https://gamebanana.com/mods/743269>. His source: <https://github.com/raald/hyrule-survivors>.
His license: [CC BY-NC-ND 4.0](https://creativecommons.org/licenses/by-nc-nd/4.0/). All the credit for it is his.

The owner (12-07): "add it to our launcher as a toggle people can turn on to play in the main game, also i'd like it to be
able to be updated. Make sure to give credit though before they even download, and credit inside our source", then "I dont
want it in the mods tab": it is a switch on the Play page, under Evil HD and Remastered textures.

## Why it is built, not shipped

Hyraald's license allows sharing only unchanged and never for sale, and his GameBanana permissions allow anyone to download
and install it but ask first for redistributing or changing it. His mod is also generated from each player's own game files.
So Triforce carries none of it and changes none of it:

1. GameBanana's API (`apiv11/Mod/743269`): his newest **Python installer** file (a `.zip` whose name says python; not his
   Windows exe, Linux or Mac packages). Asked when the Play page shows, at most every 6 hours, and on Check for updates.
2. That zip, from his GameBanana page, unpacked into `<install>\hyrule-survivors\installer\<file id>\` (the folder holding
   `install.py` beside `requirements.txt` and `mod-source`).
3. The Python his own Windows setup bundles: python.org's embeddable `python-3.13.16-embed-amd64.zip`, its SHA-256 pinned,
   with `Lib/site-packages` added to its `._pth` as his setup adds it, and the package versions his `requirements.txt` pins,
   each wheel from PyPI checked against the SHA-256 PyPI lists (`<install>\hyrule-survivors\python-3.13.16-<pins>\`).
4. His installer, run as he documents it, with no window:
   `install.py --romfs <game>\romfs --output-dir <game>\mods\.making-hs-<id> --output-name HylianSurvivors --setup-log <log>`.
   It builds the mod from the game folder's own `romfs` in about 4 to 5 minutes (about 990 files, 45 MB; RomFS only, no
   code patches). The page shows the progress lines of his it knows (`HS_SETUP`); his own words and errors go to his log in
   `<install>\hyrule-survivors\logs\`.
5. The result goes to `mods\NN-Hyrule Survivors\` with `triforce_mod.json` (`gamebanana_id` 743269, `gamebanana_file`,
   `version`, `source`, `license`), through the GameBanana install's own placing (`place_built`): an update keeps the
   folder's place in the order and its on or off, and the version before goes to `mods\.removed`.

The game loads it as any RomFS mod (`host/mods.c`). On and off is the mods folder's rename (`-` in front). Windows only
for now; on Linux the sheet points to Hyraald's own installers.

## Credit, before anything is downloaded

The row's first press (Get it) opens its sheet: what it is, **Made by Hyraald, not by Triforce**, links to his GameBanana
page, his source and his license, and what Get it does. Only its main button downloads. The Mods page leaves it out (its
GameBanana card would install the installer zip as if it were a mod).

| Piece | Where |
|---|---|
| The logic | `launcher-rs/crates/tf-features/src/mods/hyrule_survivors.rs` (`HyruleSurvivors`: `check`, `pick`, `build`, `installed`) |
| The commands | `launcher-rs/crates/triforce-launcher/src/backend/hs.rs`: `hs.main`, `hs.check`, `hs.stop`, `hs.remove`, `hs.page`, `hs.source`, `hs.license`; its state `hs` goes with the Play page's |
| The page | `launcher/ui/index.html` `#hsRow`, `app.js` `drawHsRow` / `openHsSheet`, `app.css` (`.hsrow`, `.hscredit`); the preview's `#hs` and `#hson` |
| The lab | `cargo run --release -p tf-features --example hs_try -- <root> [--again-off]` (a test run: `<root>\game\romfs` is read, everything is written inside root) |
