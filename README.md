# Luminescent Platinum: Switch 2 layout fix (unofficial)

A small patcher that lets **[Luminescent Platinum](https://luminescent.team/)** (the Brilliant Diamond / Shining Pearl romhack by Team Luminescent) run on setups that load the game's code differently from a Switch 1. The main example is a **Switch 2 running Switch 1 games through kaiHEN + NX2 BreRun**.

> **New: now works directly on the Switch 2.** The patcher was recently updated to also come as a homebrew app (`lumi-switch2-fix.nro`) that runs straight from the homebrew menu on your Switch 2 — no PC or Python needed. It finds the files on your SD card, patches them, backs up what it replaces and installs the result. See [Option A](#option-a-on-your-switch-2-homebrew-app).

> **New in 1.2.0: Shining Pearl.** Shining Pearl 1.3.0 with Luminescent 2.2F SP is now supported and tested on a Switch 2, alongside Brilliant Diamond. Each game uses its own Luminescent files and folders (see [Option A](#option-a-on-your-switch-2-homebrew-app)).

> **New in 1.3.0: games installed on the console.** A HOME-screen mode for an eShop or cartridge copy with the 1.3.0 update, using kaiHEN's mods. It needs only the Luminescent release, no game dump. See [Option C](#option-c-a-game-installed-on-the-console-home-screen).

> **Unofficial.** This project is not made, endorsed or supported by Team Luminescent, Nintendo, Game Freak, ILCA, or the kaiHEN / NX2 BreRun developers. Please **don't take problems with this patcher to the Luminescent team**. Open an issue here instead.

> **Made with heavy use of AI.** Most of this project — the reverse-engineering, the patcher code and this README — was written with an AI assistant (Claude, by Anthropic), with a person testing every build on real hardware. It has been tested on one setup only (see [Tested configuration](#tested-configuration)). Review the code yourself if that matters to you, keep backups, and use it at your own risk.

**Luminescent Platinum website:** <https://luminescent.team/> — features, FAQ, install guide and download links for the official release.

## The problem it fixes

Luminescent is built for a Switch 1, where the game's code (`main`, `subsdk0`) and the mod's code (`subsdk1`) are loaded **back to back** in memory. Its code patch and its code module use fixed distances between them. On other loaders the modules end up at different addresses, so those fixed distances point to the wrong place. The result is a crash at the Switch logo, a crash during the loading icons, or the Pokémon Center nurse warning *"something isn't right with your mod install"*.

## What the patcher changes

Counts are for the 1.3.0 games with Luminescent 2.2F. It rewrites every place where the two modules refer to each other, so the real address is looked up **while the game runs**, from the system's dynamic-linker module list:

| | Brilliant Diamond | Shining Pearl | How it's fixed |
|---|---|---|---|
| Jumps from the game into the mod (the `.ips` patch) | 105 | 106 | Routed through a small stub and a "walker" that finds the mod's real address |
| Jumps from the mod back into the game | 1,228 (298 functions) | 1,224 (289 functions) | Routed through a matching walker inside the mod |
| Pointers stored in the mod that point into the game | 116 | 115 | Rewritten with correct values the first time the game enters the mod |

The walkers preserve every register and the condition flags (except the scratch registers `x16`/`x17`), because many of the mod's hooks jump into and back out of the middle of game functions. Code space comes from game functions the mod replaces anyway, and from unused padding inside the mod's own file, so nothing that's still used is moved or overwritten. Shining Pearl's version of the mod has less padding, so for it the stubs for ordinary function calls are 4 bytes instead of 8: a shared entry reads the calling instruction through the return address to work out which stub was used. Brilliant Diamond's output is unchanged. The method doesn't depend on where the modules end up, so it should also work on a normal Switch 1, but that hasn't been tested.

## What you need

- **Your own** dump of **Pokémon Brilliant Diamond** or **Shining Pearl**, with the **1.3.0 update**. The patcher needs the game's unpacked ExeFS (`main` and `subsdk0`). This project doesn't include or download any game files.
- The official **Luminescent Platinum 2.2F** release zip for that game (Luminescent has separate **BD** and **SP** downloads), from the Luminescent team's official channels (see [luminescent.team](https://luminescent.team/)).
- Either the **Switch app** (`lumi-switch2-fix.nro` from [Releases](../../releases)), or, for the PC version, **Python 3.8+**.
- For [Option C](#option-c-a-game-installed-on-the-console-home-screen) (a game installed on the console), no game dump: just the game installed with the 1.3.0 update. Optional for the PC version: `pip install lz4` makes it faster and produces output that's byte-identical to the tested build. Without it, a slower built-in compressor is used (about 30 seconds); it decodes to exactly the same code and data, but hasn't been tested on a console yet.

Both versions check every input against the exact files they were tested with, and refuse anything else unless you explicitly confirm (`--force` on PC, the **Y** button in the app).

## Option A: on your Switch 2 (homebrew app)

1. **Import the game in NX2 BreRun** with the 1.3.0 update. Name the update file after the base game with `.update.nsp` added, for example `Game.nsp` and `Game.nsp.update.nsp`. Check that BreRun shows version 1.3.0. Launch the plain game once so BreRun prepares it.
2. **Install Luminescent's game data as a mod pack.** The zip is too big for BreRun's ZIP importer, so extract it and copy the `romfs` folder to
   - Brilliant Diamond: `sdmc:/switch/nx2-brerun/contents/0100000011D90000/mods/Luminescent/romfs/`
   - Shining Pearl: `sdmc:/switch/nx2-brerun/contents/010018E011D92000/mods/Luminescent/romfs/`

   Then enable the pack in BreRun. Don't install the `.ips` anywhere it would be loaded: the app builds it into `main`.
3. **Give the app Luminescent's code files.** From the extracted release, copy the whole `exefs` folder (it holds `subsdk1` and the `.ips`) to
   - Brilliant Diamond: `sdmc:/switch/lumi-switch2-fix/lumi/BD/exefs/`
   - Shining Pearl: `sdmc:/switch/lumi-switch2-fix/lumi/SP/exefs/`

   The app pairs each `.ips` with the `subsdk1` next to it. It also finds the files inside a mod pack's own `exefs` folder (`.../mods/Luminescent/exefs/`), and in the older layout (`lumi/exefs/subsdk1` with BD's `.ips` in `lumi/`).
4. **Copy `lumi-switch2-fix.nro`** from [Releases](../../releases) to `sdmc:/switch/`.
5. **Run "Lumi Switch 2 Fix"** from the homebrew menu. If you've set up both games, it asks which one to patch. It shows what it found; press **A** to patch and install. Compressing the game code takes a minute or two.
6. **Launch the game from NX2 BreRun** with the Luminescent mod pack enabled. On a new game, the language screen should have a gold background. The party screen should offer nicknaming and move changes, and the Pokémon Center nurse should act normally.

What the app does, in order:

- Finds the games' `main` and `subsdk0` in BreRun's import folders (`<game file>.nxbrerun/exefs/`), matches each to Luminescent's `.ips` for its build ID and the `subsdk1` that goes with it, and finds the game's BreRun prepared folder (`/nx2-brerun/native-switch/<title ID>-<id>/`). If it finds more than one candidate, it asks you to pick.
- Checks every input against the versions it knows (BD and SP 1.3.0 with Luminescent 2.2F). Anything else needs **Y** to continue anyway.
- Patches exactly like the PC version, with a progress bar while it compresses. With known inputs, it then checks that the result is **byte-for-byte identical to the build tested on a Switch 2**, and writes nothing if it isn't.
- Backs up the files it's about to replace to `sdmc:/switch/lumi-switch2-fix/backup/<folder>-<date>-<time>/`.
- Writes the new `exefs/main` and `exefs/subsdk1` in place, reads each file back to check it, removes the `subsdk1.stub` placeholder, and updates BreRun's two fingerprint lists. It only writes to the SD card. If a write fails, it shows which file, which step and why.

If BreRun re-imports or re-prepares the game later, just run the app again. To undo the last run, copy the files from its backup folder back into the prepared folder, keeping the same layout. To go back to the unmodified game, see [Uninstalling](#uninstalling-back-to-the-unmodified-game).

## Option B: on a PC (Python)

```
python lumi_switch2_patch.py --exefs <your game's exefs folder> --lumi <Luminescent zip or extracted folder> --out <output folder> [--brerun-prepared <BreRun prepared folder>]
```

Output: `<out>/exefs/main` and `<out>/exefs/subsdk1`. If you pass `--brerun-prepared`, it also writes updated `.brerun-exefs-inventory-v1` and `.brerun-exefs-content-v1` files to `<out>`.

### With NX2 BreRun (tested setup)

1. **Import the game in BreRun** with the 1.3.0 update. Name the update file after the base game with `.update.nsp` added, for example `Game.nsp` and `Game.nsp.update.nsp`. Check that BreRun shows version 1.3.0. Launch the plain game once so BreRun prepares it.
2. **Install Luminescent's game data as a mod pack.** The zip is too big for BreRun's ZIP importer, so extract it and copy the `romfs` folder to
   - Brilliant Diamond: `sdmc:/switch/nx2-brerun/contents/0100000011D90000/mods/Luminescent/romfs/`
   - Shining Pearl: `sdmc:/switch/nx2-brerun/contents/010018E011D92000/mods/Luminescent/romfs/`

   Then enable the pack in BreRun. Don't install the `.ips` anywhere: this patcher builds it into `main`.
3. **Copy these from the SD card to your PC** (or point the patcher straight at them through a card reader):
   - the import folder's ExeFS: `<your game file>.nsp.nxbrerun/exefs/`, next to your game file (for example `sdmc:/games/`). It contains `main` and `subsdk0`.
   - the prepared folder: `sdmc:/nx2-brerun/native-switch/<title ID>-<id>/`, which contains `.brerun-exefs-inventory-v1`. The title ID is `0100000011d90000` for Brilliant Diamond and `010018e011d92000` for Shining Pearl.
4. **Run the patcher** with `--brerun-prepared` pointing at that prepared folder.
5. **Copy the output** into the prepared folder on the SD card: `exefs/main` and `exefs/subsdk1` into its `exefs/` subfolder, and the two `.brerun-exefs-*` files into the prepared folder itself, replacing the existing files. If there's a `subsdk1.stub` placeholder in `exefs/`, delete it.
6. **Launch.** On a new game, the language screen should have a gold background. The party screen should offer nicknaming and move changes, and the Pokémon Center nurse should act normally.

If BreRun re-imports or re-prepares the game later, it discards these files. Repeat steps 3–5.

## Option C: a game installed on the console (HOME screen)

For an **eShop or cartridge copy** of Brilliant Diamond or Shining Pearl, with the **1.3.0 update installed**, launched from the HOME screen with kaiHEN's mods (LayeredFS) turned on. Plain Luminescent crashes this way too, so it needs the fix. This mode needs **only the Luminescent release**: no game dump, no keys, no PC.

Instead of a patched copy of the game's code, the app writes a rewritten `.ips` patch (Luminescent's patch with the fix built in) that kaiHEN applies to the installed game's own code at launch, plus the patched `subsdk1`. Applied to the 1.3.0 code, that `.ips` gives exactly the same code and data as the builds tested through BreRun.

1. **Back up the game's save.** Played this way, Luminescent uses the game's normal save, and it **can't use a save from the unmodified game**: start Luminescent on a **user profile that has no Brilliant Diamond / Shining Pearl save**, or back up and delete the existing save first. Keep the console offline (see [Limits and warnings](#limits-and-warnings)).
2. **Install Luminescent's game data** in kaiHEN's mod folder:
   - Brilliant Diamond: `sdmc:/kaihen/contents/0100000011D90000/romfs/`
   - Shining Pearl: `sdmc:/kaihen/contents/010018E011D92000/romfs/`
3. **Give the app Luminescent's code files**, the same as in Option A: copy the release's `exefs` folder to `sdmc:/switch/lumi-switch2-fix/lumi/BD/exefs/` or `.../lumi/SP/exefs/`. If you already set Luminescent up the kaiHEN way (its `subsdk1` in `kaihen/contents/<title ID>/exefs/` and its `.ips` in `kaihen/exefs_patches/<folder>/`), the app finds them there too. Keep a copy in `lumi/BD/exefs/` or `lumi/SP/exefs/` anyway, so you can run the app again later.
4. **Run "Lumi Switch 2 Fix"** and choose **"<game> - HOME screen"**, then press **A**.
5. **Launch the game from the HOME screen** with kaiHEN running, on the user profile from step 1.

The app writes:
- `sdmc:/kaihen/contents/<title ID>/exefs/subsdk1` (the patched mod)
- `sdmc:/kaihen/exefs_patches/lumi-switch2-fix/<build ID>.ips` (the rewritten patch)

It also removes Luminescent's own `.ips` from `sdmc:/kaihen/exefs_patches/`, because the new one replaces it and both must not be applied. Everything it replaces or removes is backed up to `sdmc:/switch/lumi-switch2-fix/backup/home-<title ID>-<date>-<time>/`.

On a PC: `python lumi_switch2_patch.py --home --lumi <Luminescent zip or folder> --out <output folder>` (add `--game BD` or `--game SP` if the folder has both). Copy the `kaihen` folder it makes to the root of your SD card.

**To undo it:** delete those two files (and the `romfs` folder, to remove Luminescent completely), or turn kaiHEN's mods off.

## Troubleshooting

- **Nicknaming a Pokémon (or anything that opens the on-screen keyboard) freezes or crashes the game.** This is a known kaiHEN bug, not this patch or Luminescent: while a game has a RomFS mod active (Luminescent always does), kaiHEN's mod loader freezes the system's library applets, including the software keyboard. It's fixed in kaiHEN [pull request #76](https://github.com/ouncebrew/kaihen/pull/76), which isn't in a kaiHEN release yet (the newest is 20261201.1). Until a kaiHEN update includes it, skip nicknames (party menu, after catching, Name Rater), and save before trying. Once it's fixed in kaiHEN, nicknaming should work with no change here.
- **NX2 BreRun: protect your save if the patch gets undone.** If BreRun re-imports or re-prepares the game, it rebuilds its folder from the original files and the patch is gone until you run the patcher again. Luminescent's save can't be used by the unpatched game: it starts fresh, saves an empty game, and when you close it BreRun copies that empty save back into the slot, replacing your progress. So:
  - If Luminescent boots as plain Brilliant Diamond / Shining Pearl, or shows a message about the save data or starting a new save, **close it without saving** and run the patcher again before launching.
  - Before changing anything (re-running the patcher, changing BreRun settings, trying a new version), back up with **Y → Options → Back up saved data** in BreRun, or test in a spare save slot.
  - Lost a save this way? BreRun keeps automatic copies of each slot in `sdmc:/switch/nx2-brerun/contents/<title ID>/backups/slot-<n>/`. A folder **without** `return-` in its name is the copy taken *before* a launch. Your save is usually in the newest one of those from before it went missing. Copy its `SaveData.bin` and `Backup.bin` back into `.../saves/slot-<n>/<user ID>/`, after keeping a copy of what's there.
- **HOME-screen mode: pressing A on the title screen loops back to the intro video.** The game found a save from the unmodified game, which Luminescent can't use. Launch it from a user profile with no Brilliant Diamond / Shining Pearl save (or back up and delete that save).
- **Crashes on startup:** try a **different user profile** for the game from the one you used to open the homebrew menu (BreRun). This fixed a startup crash for me. It's unclear why, but it's worth trying before anything else.
- **The app says a file wasn't found:** it tells you which one and where it looked. The most common causes are the plain game never having been launched from BreRun (so there's no prepared folder yet), or the Luminescent files not being in `sdmc:/switch/lumi-switch2-fix/lumi/BD/exefs/` (Brilliant Diamond) or `sdmc:/switch/lumi-switch2-fix/lumi/SP/exefs/` (Shining Pearl).
- **The app runs out of memory:** it needs roughly 150 MB. If your homebrew menu runs with limited memory, start it through a game instead of the Album (title takeover), if your setup offers that.

## Uninstalling (back to the unmodified game)

The patch only replaces files in NX2 BreRun's **prepared** folder. Your original game files in the import folder (`<game file>.nxbrerun/exefs/`) are never changed, so going back to vanilla means turning Luminescent off and letting BreRun rebuild the prepared folder from those originals.

1. **Back up your saves first.** Luminescent has its own save handling, so don't load a Luminescent save in the unmodified game (or the other way round). Keep your Luminescent save safe and use a different save slot, or a new save, for vanilla.
2. **Turn off the Luminescent mod pack in NX2 BreRun.** You don't need to delete it. Leaving it switched off stops Luminescent's game data from loading.
3. **Move the prepared folder off the SD card**, or rename it: `sdmc:/nx2-brerun/native-switch/<title ID>-<id>/` (`0100000011d90000-...` for Brilliant Diamond, `010018e011d92000-...` for Shining Pearl). Moving or renaming it, rather than deleting it, means you can put it back if something goes wrong.
4. **Launch the plain game from NX2 BreRun.** BreRun should prepare it again from the original files, the same way it did when you first imported the game. If it doesn't, re-import the game with the 1.3.0 update.

Don't use the app's backup folder (`sdmc:/switch/lumi-switch2-fix/backup/`) to go back to vanilla. It holds whatever was in the prepared folder before the app last ran, which may already be a patched build.

**Going back to Luminescent later:** turn the mod pack back on and run the patcher again (the Switch app, or the PC version). Your Luminescent files can stay in `sdmc:/switch/lumi-switch2-fix/lumi/BD/exefs/` and `.../lumi/SP/exefs/`, so there's nothing to copy again.

## Tested configuration

- Switch 2, kaiHEN 20261201.1, NX2 BreRun 0.9.5
- Patched with the PC version 1.0.0 and the Switch app 1.1.0 (Brilliant Diamond), and the Switch app 1.2.0 (Shining Pearl), built with libounce 20261127
- Pokémon Brilliant Diamond 1.3.0 (US), Luminescent Platinum 2.2F
- Pokémon Shining Pearl 1.3.0 (US), Luminescent Platinum 2.2F SP
- HOME-screen mode (Switch app 1.3.0): tested by a second tester with an installed copy of Brilliant Diamond, on a user profile without an existing save. Shining Pearl uses the same method; its `.ips`, applied to the 1.3.0 code, gives exactly the same code and data as the SP build tested through BreRun
- BreRun Service stand-in tested both **on** and **off**, with both games. The donor was a different game from the one BreRun was opened from (opened from New Pokémon Snap, donor Super Mario RPG).
- Tested through the early game: new game, party menu features, Pokémon Center.

Both stand-in settings work with this patch. With the stand-in off, the game saves through the donor game's save slot, and BreRun swaps it back when you reopen BreRun, so **always close the game normally and reopen BreRun afterwards**. Either way, back up your saves: Luminescent has its own custom save handling.

## Limits and warnings

- The Switch app is new. It has been tested on one Switch 2 (see [Tested configuration](#tested-configuration)). Its patching code is a C port of the Python version and produces byte-identical output (checked on a PC, and the app checks again on your console). Please report problems in [Issues](../../issues).
- Brilliant Diamond 1.3.0 and Shining Pearl 1.3.0, each with Luminescent 2.2F, are tested on a console. Other Luminescent versions may work with `--force` (all values are read from the files), but nobody has tested them. Reports are welcome.
- Only part of the game has been played with this patch. If it crashes somewhere specific, please open an issue saying where.
- Homebrew and romhacks carry risks. Use your own dumps, stay offline while playing modified games, and keep backups.
- **The HOME-screen mode (Option C) uses your real installed game and its normal save.** Team Luminescent advises against playing Luminescent on a console's normal system because modified Pokémon and files could put it at risk of a ban, so keep the console offline (no online trading or battles) while it's installed, and back up your save first.

## Building the Switch app yourself

Every release's `.nro` is built by GitHub Actions from the code in this repository (see the [Actions](../../actions) tab), so you don't have to build it. If you want to:

The app is a native **Switch 2** app. It's built with devkitPro plus **kaiHEN's Switch 2 devkit** ([ounce-devkit](https://github.com/ouncebrew/ounce-devkit): libounce, a libnx-compatible library). kaiHEN warns that an app *"was built for the Switch 1 or with an older Switch 2 devkit"* if it's built with plain libnx, so use the Switch 2 devkit.

**With GitHub (no installs):** fork this repository, open the **Actions** tab of your fork, enable workflows, and run **Build Switch app** (or push a commit). When it finishes, download `lumi-switch2-fix-nro` from the run's **Artifacts** section. It's a zip containing the `.nro`.

**With Docker (Windows, macOS or Linux):** build kaiHEN's devkit image once, then build the app with it. From any folder:

```
git clone https://github.com/ouncebrew/ounce-devkit
docker build -t ounce-devkit ounce-devkit
```

Then, from this repository's folder:

```
docker run --rm -v "$PWD:/src" -w /src ounce-devkit make -C switch
```

(In Windows PowerShell use `${PWD}` instead of `$PWD`.) The app is written to `switch/lumi-switch2-fix.nro`.

**With devkitPro installed:**

1. Install devkitPro by following the [official guide](https://devkitpro.org/wiki/Getting_Started). On Windows, use the graphical installer and select the **Switch Development** component. On macOS or Linux, install devkitPro pacman, then run `sudo dkp-pacman -S switch-dev`.
2. Install kaiHEN's Switch 2 devkit. In a terminal (on Windows, the **MSYS2** shell that devkitPro installs):

   ```
   git clone https://github.com/ouncebrew/ounce-devkit
   sh ounce-devkit/install.sh
   ```

   This adds kaiHEN's signed package repository to devkitPro's pacman and installs `libounce`, `ouncevk` and `libkaihen`. Update them later with `dkp-pacman -Syu` (on Windows, `pacman -Syu`).
3. Go to this repository's folder and run:

   ```
   make -C switch
   ```

4. The app is written to `switch/lumi-switch2-fix.nro`. Run `make -C switch clean` to start over.

Everything else the app needs is already in this repository: the source code is in `switch/source/`, and LZ4 1.9.4 (the exact compressor version that produced the tested build) is in `switch/lz4/`.

**Switch 1 build:** `make -C switch SWITCH1=1` builds with plain libnx instead (no kaiHEN devkit needed). It's untested, and the Switch 2 app is what the releases contain. Run `make -C switch clean` when switching between the two.

**PC test build (no devkitPro needed):** `make -C switch/host` builds `switch/host/lumi-switch2-fix-host`, a version of the app that runs on a PC against a folder laid out like an SD card (`./switch/host/lumi-switch2-fix-host /path/to/sd-copy`). It answers every question with "yes" and is meant for testing changes, not for normal use. It needs a C compiler (gcc or clang) and make.

## Credits and licenses

- **Luminescent Platinum** © Team Luminescent. Its code module is licensed under BSD-3-Clause and is based on **exlaunch** by shadowninja108 (GPLv2). Its game data is licensed under GPLv3. This patcher contains none of their files; you supply the official release, and the patcher modifies it on your machine. See [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
- **NX2 BreRun** and **kaiHEN** are separate projects by their respective authors.
- The Switch app includes **LZ4** by Yann Collet (BSD 2-Clause, in `switch/lz4/`) and is built with **libounce** by ouncebrew, kaiHEN's libnx-compatible Switch 2 library based on **libnx** by switchbrew (ISC). See [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
- This patcher: see [LICENSE](LICENSE).
