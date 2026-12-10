// (Triforce, the radial menus) The radial menus' item names in the game's language (item_names.cpp), from its own message files
#pragma once

// item: the item's name in the game's files ("Item_Hookshot"); its name in the game's language, or fallback while the files
// are read (on a thread of their own, the first time and after the Game language row changes) or have none. The text stays
// valid for the rest of the run (each language's names are kept once read).
const char* item_name_text(const char* item, const char* fallback);
