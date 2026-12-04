# RadioLib (vendored)

- Source: https://github.com/jgromes/RadioLib, commit `6d8934836678d8894e3d556550475b37dce3e2b6` (7.7.1 plus later fixes).
- License: MIT (`license.txt`, unchanged). The rest of this repository is GPL-3.0-only; MIT code may be used in it.
- Copied unmodified (`src/`, `library.json`, `CMakeLists.txt`, `README.md`, `license.txt`).
- Only the SX126x and LR2021 modules are built, together with `Module`, `Hal`, `PhysicalLayer`, `utils/`, the shared LR11x0/LR2021
  base `modules/LR11x0/LR_common.cpp` and the ESP-IDF HAL `src/hal/ESP-IDF`. Every other module and protocol is excluded with
  `RADIOLIB_EXCLUDE_*` in `components/mt_radio/CMakeLists.txt`. This directory is not an ESP-IDF component by itself
  (it is outside `components/`); `components/mt_radio` compiles the files it needs.
