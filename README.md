# Luminescent Platinum: Switch 2 layout fix (unofficial)

A small patcher that lets **[Luminescent Platinum](https://luminescent.team/)** (the Brilliant Diamond romhack by Team Luminescent) run on setups that load the game's code differently from a Switch 1. The main example is a **Switch 2 running Switch 1 games through kaiHEN + NX2 BreRun**.

> **Unofficial.** This project is not made, endorsed or supported by Team Luminescent, Nintendo, Game Freak, ILCA, or the kaiHEN / NX2 BreRun developers. Please **don't take problems with this patcher to the Luminescent team**. Open an issue here instead.

> **Made with heavy use of AI.** Most of this project — the reverse-engineering, the patcher code and this README — was written with an AI assistant (Claude, by Anthropic), with a person testing every build on real hardware. It has been tested on one setup only (see [Tested configuration](#tested-configuration)). Review the code yourself if that matters to you, keep backups, and use it at your own risk.

**Luminescent Platinum website:** <https://luminescent.team/> — features, FAQ, install guide and download links for the official release.

## The problem it fixes

Luminescent is built for a Switch 1, where the game's code (`main`, `subsdk0`) and the mod's code (`subsdk1`) are loaded **back to back** in memory. Its code patch and its code module use fixed distances between them. On other loaders the modules end up at different addresses, so those fixed distances point to the wrong place. The result is a crash at the Switch logo, a crash during the loading icons, or the Pokémon Center nurse warning *"something isn't right with your mod install"*.

## What the patcher changes

It rewrites every place where the two modules refer to each other, so the real address is looked up **while the game runs**, from the system's dynamic-linker module list:

| | Count (BD 1.3.0 + Lumi 2.2F) | How it's fixed |
|---|---|---|
| Jumps from the game into the mod (the `.ips` patch) | 105 | Routed through a small stub and a "walker" that finds the mod's real address |
| Jumps from the mod back into the game | 1,228 (298 functions) | Routed through a matching walker inside the mod |
| Pointers stored in the mod that point into the game | 116 | Rewritten with correct values the first time the game enters the mod |

The walkers preserve every register and the condition flags (except the scratch registers `x16`/`x17`), because many of the mod's hooks jump into and back out of the middle of game functions. Code space comes from game functions the mod replaces anyway, and from unused padding inside the mod's own file, so nothing that's still used is moved or overwritten. The method doesn't depend on where the modules end up, so it should also work on a normal Switch 1, but that hasn't been tested.

## What you need

- **Your own** dump of **Pokémon Brilliant Diamond** with the **1.3.0 update**. The patcher needs the game's unpacked ExeFS (`main` and `subsdk0`). This project doesn't include or download any game files.
- The official **Luminescent Platinum 2.2F (BD)** release zip, from the Luminescent team's official channels (see [luminescent.team](https://luminescent.team/)).
- **Python 3.8+**. Optional: `pip install lz4` makes it faster and produces output that's byte-identical to the tested build. Without it, a slower built-in compressor is used (about 30 seconds); it decodes to exactly the same code and data, but hasn't been tested on a console yet.

The patcher checks every input against the exact files it was tested with, and refuses anything else unless you add `--force`.

## Usage

```
python lumi_switch2_patch.py --exefs <your game's exefs folder> --lumi <Luminescent zip or extracted folder> --out <output folder> [--brerun-prepared <BreRun prepared folder>]
```

Output: `<out>/exefs/main` and `<out>/exefs/subsdk1`. If you pass `--brerun-prepared`, it also writes updated `.brerun-exefs-inventory-v1` and `.brerun-exefs-content-v1` files to `<out>`.

### With NX2 BreRun (tested setup)

1. **Import the game in BreRun** with the 1.3.0 update. Name the update file after the base game with `.update.nsp` added, for example `Game.nsp` and `Game.nsp.update.nsp`. Check that BreRun shows version 1.3.0. Launch the plain game once so BreRun prepares it.
2. **Install Luminescent's game data as a mod pack.** The zip is too big for BreRun's ZIP importer, so extract it and copy the `romfs` folder to
   `sdmc:/switch/nx2-brerun/contents/0100000011D90000/mods/Luminescent/romfs/`
   Then enable the pack in BreRun. Don't install the `.ips` anywhere: this patcher builds it into `main`.
3. **Copy these from the SD card to your PC** (or point the patcher straight at them through a card reader):
   - the import folder's ExeFS: `sdmc:/Games/<your game file>.nsp.nxbrerun/exefs/` (contains `main` and `subsdk0`)
   - the prepared folder: `sdmc:/nx2-brerun/native-switch/0100000011d90000-<id>/` (contains `.brerun-exefs-inventory-v1`)
4. **Run the patcher** with `--brerun-prepared` pointing at that prepared folder.
5. **Copy the output** into the prepared folder on the SD card: `exefs/main` and `exefs/subsdk1` into its `exefs/` subfolder, and the two `.brerun-exefs-*` files into the prepared folder itself, replacing the existing files. If there's a `subsdk1.stub` placeholder in `exefs/`, delete it.
6. **Launch.** On a new game, the language screen should have a gold background. The party screen should offer nicknaming and move changes, and the Pokémon Center nurse should act normally.

If BreRun re-imports or re-prepares the game later, it discards these files. Repeat steps 3–5.

### Troubleshooting

- **Crashes on startup:** try a **different user profile** for the game from the one you used to open the homebrew menu (BreRun). This fixed a startup crash for me. It's unclear why, but it's worth trying before anything else.

### Uninstalling (back to vanilla Brilliant Diamond)

The patch only replaces files in NX2 BreRun's **prepared** folder. Your original game files in the import folder (`<game file>.nxbrerun/exefs/`) are never changed, so going back to vanilla means turning Luminescent off and letting BreRun rebuild the prepared folder from those originals.

1. **Back up your saves first.** Luminescent has its own save handling, so don't load a Luminescent save in vanilla BD (or the other way round). Keep your Luminescent save safe and use a different save slot, or a new save, for vanilla.
2. **Turn off the Luminescent mod pack in NX2 BreRun.** You don't need to delete it. Leaving it switched off stops Luminescent's game data from loading.
3. **Move the prepared folder off the SD card**, or rename it: `sdmc:/nx2-brerun/native-switch/0100000011d90000-<id>/`. Moving or renaming it, rather than deleting it, means you can put it back if something goes wrong.
4. **Launch the plain game from NX2 BreRun.** BreRun should prepare it again from the original files, the same way it did when you first imported the game. If it doesn't, re-import the game with the 1.3.0 update.

**Going back to Luminescent later:** turn the mod pack back on and run the patcher again and copy its output back, as in [Usage](#usage).

### Tested configuration

- Switch 2, kaiHEN 20261201.1, NX2 BreRun 0.9.5
- Pokémon Brilliant Diamond 1.3.0 (US), Luminescent Platinum 2.2F
- BreRun Service stand-in **off**. The donor was a different game from the one BreRun was opened from (opened from New Pokémon Snap, donor Super Mario RPG).
- Tested through the early game: new game, party menu features, Pokémon Center.

With the stand-in off, the game saves through the donor game's save slot, and BreRun swaps it back when you reopen BreRun. **Always close the game normally and reopen BreRun afterwards**, and back up your saves. The stand-in being **on** is untested with this patch. Luminescent has its own custom save handling, so test carefully, with backups.

## Limits and warnings

- Only Brilliant Diamond 1.3.0 + Luminescent 2.2F is tested. Shining Pearl, or other Luminescent versions, may work with `--force` (all values are read from the files), but nobody has tested them yet. Reports are welcome.
- Only part of the game has been played with this patch. If it crashes somewhere specific, please open an issue saying where.
- Homebrew and romhacks carry risks. Use your own dumps, stay offline while playing modified games, and keep backups.

## Credits and licenses

- **Luminescent Platinum** © Team Luminescent. Its code module is licensed under BSD-3-Clause and is based on **exlaunch** by shadowninja108 (GPLv2). Its game data is licensed under GPLv3. This patcher contains none of their files; you supply the official release, and the patcher modifies it on your machine. See [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
- **NX2 BreRun** and **kaiHEN** are separate projects by their respective authors.
- This patcher: see [LICENSE](LICENSE).
