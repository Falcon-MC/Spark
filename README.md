# FalconSpark

The [spark](https://github.com/EndstoneMC/spark) profiler for [Falcon](https://github.com/Falcon-MC/Falcon): flame
graphs, tick monitor and health reports, through `/spark`.

It is an internal plugin: it uses the server's own classes, so it only loads in the exact server build it was compiled
against.

## Install

Take the zip named after your exact Falcon version from the
[releases](https://github.com/Falcon-MC/Spark/releases), extract it into the server's `plugins` folder and restart.
`/spark` is for operators who manage the server.

For another version of Falcon, or one you built yourself, build the plugin as below.

## Build

You need:

- Linux
- Falcon 1.1.0 or later
- CMake 3.29, Ninja, `make`, the compiler the server was built with, zlib and OpenSSL with their headers
  and static libraries

Download `FalconSDK-linux.tar.gz` of your server's release and extract it, then:

```sh
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DFALCON_SDK_DIR=/path/to/FalconSDK
cmake --build build
```

With a server you built yourself, pass `-DFALCON_BUILD_DIR=/path/to/Falcon/build` instead.

Put `libFalconSpark.so` and `plugin.json` in `plugins/FalconSpark/`.

## What a profile contains

Profiles and health reports are uploaded to spark's public viewer: anyone with the link can read them. Besides the
timings, they carry the names of your worlds, plugins and packs, the game rules and where entities are. Seeds, addresses
and passwords are not added.

## Credits and license

Written by SenseiTarzan. spark is made by EndstoneMC and its contributors, after the original by lucko.

The plugin links spark, which is under the GPL-3.0, so it is distributed under the [GPL-3.0](LICENSE) too. Falcon itself
stays under the LGPL-3.0.
