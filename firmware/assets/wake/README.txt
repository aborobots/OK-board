Wake word: 你好小智
Source: Espressif ESP-SR 2.4.7, model/wakenet_model/wn9_nihaoxiaozhi_tts.
The original three model files are preserved unchanged in the subdirectory.
wb_wake_model.bin is generated with the ESP-SR model/pack_model.py tool:
python managed_components/espressif__esp-sr/model/pack_model.py -m assets/wake -o wb_wake_model.bin
The binary is embedded into the app image; no new flash partition is required.
Licensing: see managed_components/espressif__esp-sr/LICENSE and related notices.
WakeNet processing is local. Only a wake event starts the XiaoZhi session.
