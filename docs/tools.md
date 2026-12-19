# Scripts in tools/

Players do not need any of these. `convert` makes everything the game needs from a retail
install. The scripts here are for maintainers: they generated FreeFT tables and source files
from retail data, and those outputs are committed.

## What the generators need

Most generators read retail data that has been **unpacked** from the `.bos` archives, plus
`entities.jsonl`, a JSON-lines dump of the decoded retail `.ent` entity files. The unpacker and
the `.ent` decoder are **not part of this repository**. Some scripts default to a maintainer's
local paths; always pass the paths as arguments. Do not commit retail files or dumps: only the
generated tables go into the repository.

| Script | Reads | Writes |
|---|---|---|
| `gen_retail_campaign.py <extracted_dir>` (or `FT_RETAIL_EXTRACTED`) | unpacked `tables/campaign.txt`, `campaigns/bos.cam`, `campaigns/mission_to_cd.txt`, `locale/game/*`, `entities.jsonl` | `src/game/retail_campaign_data.cpp` (stdout) |
| `gen_retail_item_map.py ENTITIES_JSONL TABLES_FODS OUT_H` | `entities.jsonl`, `data/tables.fods` | `src/game/retail_item_map.h` |
| `gen_retail_perks.py <BOS.exe> <locale/game dir> <out>` | the perk table in BOS.exe, perk / trait locale | `data/perks.xml` |
| `extract_mp_maps.py <core/missions dir>` | retail MP `.mis` headers | `data/mp_maps.xml` (stdout) |
| `extract_mp_pool.py <extracted_root> <tools_dir>` | `tables/mplayer.txt`, `tables/multiplayer items.txt`, the premade `.chr` files (decoded with the external decoder in `<tools_dir>`) | `data/mp_pool.xml` (stdout) |
| `extract_mission_media.py <unpacked dir> [<core dir>]` | `.mis` music and speech-node tables | `data/mission_media.xml` (stdout) |
| `extract_mission_minimaps.py <missions dir>...` | `.mis` Pip-Boy map markers | `data/mission_minimaps.xml` (stdout); `--images` also writes the map images, which `convert` now writes itself |
| `retail_items/gen_item_stats.py` (reads `FT_RETAIL_EXTRACTED`, default `<repo>/extracted`; sprites from `FREEFT_SPRITES`, default `data/sprites`) | `entities.jsonl`, `locale/game/items.txt`, converted sprites | item sheets of `data/tables.fods` (in place, idempotent) |
| `retail_items/gen_actor_protos.py` | (tables in the script, from BOS.exe) | actor protos and actor / armour combos in `data/tables.fods` (in place, idempotent) |
| `retail_items/verify_items.py` | `entities.jsonl`, locale, `data/tables.fods` | report; exit status 1 on an unexplained mismatch |

Run each script with `--help` or read its header for the details.

## Other scripts

* `format.py`: formats the C++ sources with libfwk's formatter (`-c` only checks; CI runs it).
  Python scripts are formatted with `black -l 100`.
* `release/package.py`: makes a release package (zip / tar.gz) from a Release build, with
  `release/README.txt` as the package's readme. CI runs it; see [release.md](release.md).
* `mp_stress.py`: FreeFT's older end-to-end multiplayer harness. It starts `./freeft -server`
  with a temporary config and runs `freeft_mp_stress --connect` against it.
* `test_interfaces.py`: FreeFT's older headless UI harness (gamescope + xdotool screenshots).
  It was written for FreeFT's own menus and is not part of the regression set; its menu clicks
  may not match the retail screens.
* `make_mod.sh <map>` (repository root): makes `data/maps/<map>.mod`, a CRC32-checked `diff -e`
  patch from `<map>.xml` to `<map>_mod.xml`. The game applies a `.mod` file to the converted map
  of the same name and warns when the checksum differs.

The regression tests themselves are described in [testing.md](testing.md).
