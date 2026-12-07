# Third-party notices

The same notice files accompany the Mac application and browser build. Each notice applies to the named component.

| Component | Use in this project | Notice |
| --- | --- | --- |
| OpenBW | Simulation and classic renderer, heavily adapted from the pinned source | [Upstream OpenBW](https://github.com/OpenBW/openbw/tree/a59617d62dbc8120cb6f7d4b24f293ebc6bdb67d) |
| screp, gox, Go text encodings | Replay decoding on macOS and in WebAssembly | [screp](screp.txt), [gox](gox.txt), [Go text](go-text.txt) |
| Go | Decoder runtime and browser WebAssembly support | [Go](Go.txt) |
| CascLib | Read the installed game’s CASC data | [CascLib](CascLib.txt), [component notices](CascLib-components.txt), [OpenSSL and Original SSLeay](OpenSSL-1.1.1.txt), [TACTLib](TACTLib.txt) |
| stb_image_write | PNG output | [stb_image_write](stb_image_write.txt) |
| Asio | Distributed with the pinned OpenBW source dependency | [Boost Software License](Asio.txt) |
| Emscripten, LLVM, musl | Browser JavaScript glue and linked WebAssembly C/C++ runtime | [Emscripten](Emscripten.txt), [compiler-rt](LLVM.txt), [libc++](LLVM-libcxx.txt), [libc++abi](LLVM-libcxxabi.txt), [musl](musl.txt) |

The browser engine also links Emscripten's version of Doug Lea's public-domain allocator, dlmalloc. [Allocator source](https://github.com/emscripten-core/emscripten/blob/main/system/lib/dlmalloc.c)

The native build uses the AES and hash implementations compiled into the CascLib framework. Their acknowledgments and license texts are included here. [Pinned CascLib sources](https://github.com/ladislav-zezula/CascLib/tree/9fb2d3894198d44dee2ec56c0d48b49727a124d8/src) · [OpenSSL 1.1.1w license](https://github.com/openssl/openssl/blob/OpenSSL_1_1_1w/LICENSE) · [wpa_supplicant 0.5.11 sources and BSD terms](https://w1.fi/releases/wpa_supplicant-0.5.11.tar.gz)
