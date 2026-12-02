name: Build VanlynOkeY Keypad BT

on:
  push:
  pull_request:
  workflow_dispatch:

env:
  # ESP32-C3 Super Mini = ESP32C3 Dev Module, USB CDC on boot enabled
  FQBN: esp32:esp32:esp32c3:CDCOnBoot=cdc

jobs:
  build:
    runs-on: ubuntu-latest

    steps:
      - name: Checkout
        uses: actions/checkout@v4

      - name: Setup Arduino CLI
        uses: arduino/setup-arduino-cli@v2

      - name: Install ESP32 core
        run: |
          arduino-cli config init
          arduino-cli config add board_manager.additional_urls https://espressif.github.io/arduino-esp32/package_esp32_index.json
          arduino-cli core update-index
          arduino-cli core install esp32:esp32@2.0.17

      - name: Install libraries
        run: |
          arduino-cli lib install "NimBLE-Arduino@1.4.3"
          git clone --depth 1 https://github.com/wakwak-koba/ESP32-NimBLE-Keyboard.git "$HOME/Arduino/libraries/ESP32-NimBLE-Keyboard"

      - name: Locate sketch
        run: |
          echo "Files in repo:"
          find . -type f -not -path './.git/*' | head -50
          INO=$(find . -name '*.ino' -not -path './.git/*' | head -n 1)
          if [ -z "$INO" ]; then
            echo "::error::Walang .ino file sa repo. I-upload ang VanlynOkeY_Keypad.ino"
            exit 1
          fi
          echo "Found: $INO"
          NAME=$(basename "$INO" .ino)
          mkdir -p "_sketch/$NAME"
          cp "$INO" "_sketch/$NAME/$NAME.ino"
          echo "SKETCH_PATH=_sketch/$NAME" >> "$GITHUB_ENV"

      - name: Compile
        run: |
          arduino-cli compile \
            --fqbn "$FQBN" \
            --export-binaries \
            --output-dir build \
            "$SKETCH_PATH"

      - name: List output
        run: ls -lh build

      - name: Upload firmware
        uses: actions/upload-artifact@v4
        with:
          name: VanlynOkeY_Keypad_BT_firmware
          path: |
            build/*.bin
            build/*.elf
