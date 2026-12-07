# Text tweaks

The texts the gameplay features add to the game's, in every mode and every language (the ocarina's N64 controls: the
Ocarina Controls option's third choice and its caption), and the text tools every text builder uses.

`texts/` holds the team's wording alone. The game's own text is never in it: `text_tweak.py` makes everything from each
player's own game (`nx2/make_game.py` runs it, into `<game>/text_tweak/romfs`; `host/mods.c` serves it in every mode,
under the mods' own).

## Changing the texts

Each file in `texts/` is one of the game's message files (`# <MSBT>` on its first line). Under each label:

- `[New]` the text of a label the game has none of (made in every language);
- `[Add]` a line under the game's own text.

Then:

    python text_tweak.py <game folder>              into your game (restart the game)

To find where a text you saw in the game lives, dump the game's texts and search them for the exact words:

    python mals_dump.py <game folder>/romfs <a folder outside the repo> USen

## The tools

- `mals_dump.py`: the game's texts dumped, a file per message file, each label with its text.
- `mals_edit.py`: a text archive made from the game's with labels changed or added (an edits table).
- `byml_dump.py`, `inspect_romfs.py`, `evfl_params.py`: the game's data files read.
- `ctrlguide.py`: the HUD hints' table.

`scripts/vr_text` builds VR's own texts with these tools.
