# Third-party notices

Apart from LZ4 (see the end of this file), this repository does not contain any files from the projects below. The patcher reads the official Luminescent Platinum release that the user supplies and modifies it locally. The modified output stays covered by the original licenses below, and anyone redistributing it must keep these notices.

## Luminescent Platinum (code module, `exefs/subsdk1`)

BSD 3-Clause License

Copyright (c) 2022, Team Luminescent
All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:

1. Redistributions of source code must retain the above copyright notice, this
   list of conditions and the following disclaimer.

2. Redistributions in binary form must reproduce the above copyright notice,
   this list of conditions and the following disclaimer in the documentation
   and/or other materials provided with the distribution.

3. Neither the name of the copyright holder nor the names of its
   contributors may be used to endorse or promote products derived from
   this software without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE
FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

Luminescent's own notice:

> This project is based on exlaunch by shadowninja108, which is licensed under the GPLv2.
> The source code is available on GitHub at https://github.com/shadowninja108/exlaunch
>
> This project is based on scarlet-exlaunch-base by craftyboss, which is licensed under the GPLv2.
> Minor modifications have been made to make IMGui work on BDSP.
> The source code is available on GitHub at https://github.com/craftyboss/scarlet-exlaunch-base

## Luminescent Platinum (game data, `romfs`)

Luminescent Platinum RomFS
Copyright (C) 2022-2024 The Luminescent Team
Licensed under the GNU General Public License, version 3 or (at your option) any later version.
This patcher does not modify the game data.

## Trademarks

Pokémon and Brilliant Diamond are trademarks of Nintendo, Creatures Inc. and GAME FREAK inc. This project is not affiliated with or endorsed by them.

## Included in the Switch app

### LZ4 (`switch/lz4/`)

The files in `switch/lz4/` are copies of LZ4 v1.9.4 (`lib/lz4.c`, `lz4.h`, `lz4hc.c`, `lz4hc.h`) from <https://github.com/lz4/lz4>. They are compiled into `lumi-switch2-fix.nro`. `lz4hc.c` has one small change, marked `lumi-switch2-fix`: an optional progress callback, used for the app's progress bar. It doesn't change the compressed output.

LZ4 Library
Copyright (c) 2011-2020, Yann Collet
All rights reserved.

Licensed under the BSD 2-Clause License. The full license text is in [switch/lz4/LICENSE](switch/lz4/LICENSE).

### libounce and libnx

`lumi-switch2-fix.nro` is built with and links libounce (<https://github.com/ouncebrew/libounce>), kaiHEN's Switch 2 library, which is based on libnx (<https://github.com/switchbrew/libnx>). Both are licensed under the ISC License; libounce's own license is in its repository (`LICENSES/libounce-ISC.txt`). libnx's license:

Copyright 2017-2018 libnx Authors

Permission to use, copy, modify, and/or distribute this software for any
purpose with or without fee is hereby granted, provided that the above
copyright notice and this permission notice appear in all copies.

THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
