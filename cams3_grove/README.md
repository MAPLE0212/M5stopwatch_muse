# cams3_grove

Unit CamS3-5MP のファーム。Grove の D+/D- を UART（2 Mbaud）に切り替えて、
StopWatch に JPEG を渡す。プロトコルは `main/main.c` の先頭コメント。

- ESP-IDF **5.1.4** でビルドする（`~/.espressif/esp-idf-v5.1.4`）。
  ESP-IDF 6 + esp32-camera 2.2 では、センサーが映像を出していてもフレームを受け取れなかった。
- `components/esp32-camera` は M5 の純正ファーム（m5stack/UnitCamS3-UserDemo, unitcams3-5mp ブランチ）
  に同梱されている版（Apache-2.0）。

書き込み: G0 と G を線でつないだまま Grove2USB-C で Mac に挿し、

    . ~/.espressif/esp-idf-v5.1.4/export.sh
    idf.py -p /dev/cu.usbmodemXXXX flash
