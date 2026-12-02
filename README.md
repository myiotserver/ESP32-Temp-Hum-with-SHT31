# ESP32 WROOM + SHT31: Monitoring Temperature dan Kelembapan via MQTT

Firmware membaca suhu dan kelembapan dari SHT31 setiap 5 detik, menampilkan nilainya melalui Serial Monitor, lalu mengirimkannya sebagai JSON melalui MQTT. Home Assistant menemukan dua entitas sensor secara otomatis melalui MQTT Discovery.

## Wiring

Gunakan board ESP32 WROOM DevKit dan breakout SHT31. Pastikan breakout diberi tegangan 3.3 V (cek juga spesifikasi modul yang digunakan).

| SHT31 | ESP32 WROOM | Keterangan |
| --- | --- | --- |
| VIN / VCC | 3V3 | Catu daya |
| GND | GND | Ground bersama |
| SDA | GPIO 21 | I2C SDA (default firmware) |
| SCL | GPIO 22 | I2C SCL (default firmware) |

```text
ESP32 WROOM                         SHT31
+----------------+                  +----------+
| 3V3            |----------------->| VIN/VCC  |
| GND            |----------------->| GND      |
| GPIO 21 (SDA)  |<---------------->| SDA      |
| GPIO 22 (SCL)  |<---------------->| SCL      |
+----------------+                  +----------+
```

Alamat I2C yang dicoba firmware adalah `0x44`, lalu `0x45`. Jika modul tidak terdeteksi, periksa jumper alamat dan wiring. Pin SDA/SCL dapat diubah di bagian awal `src/main.cpp`.

## Persiapan dan upload

1. Pasang Visual Studio Code dan ekstensi PlatformIO.
2. Buka folder project ini di VS Code; PlatformIO akan mengunduh platform dan library dari `platformio.ini`.
3. Sambungkan ESP32 melalui USB dan pilih port serial yang sesuai.
4. Jalankan **PlatformIO: Build**, lalu **PlatformIO: Upload**.
5. Buka **PlatformIO: Monitor** pada baud rate `115200`.

Library yang digunakan: Adafruit SHT31, PubSubClient, dan ArduinoJson.

## Konfigurasi Wi-Fi dan MQTT

Pada boot pertama (atau jika Wi-Fi yang tersimpan tidak dapat tersambung), ESP32 membuat access point:

- SSID: `ESP32-SHT31-XXXXXX` (akhiran berbeda untuk setiap perangkat)
- Password: `sht31setup`
- Halaman konfigurasi: `http://192.168.4.1/config`

Sambungkan ponsel/komputer ke access point tersebut, masukkan SSID/password Wi-Fi dan host/port broker MQTT, lalu simpan. ESP32 akan restart dan bergabung ke Wi-Fi. Setelah itu halaman konfigurasi juga tersedia di `http://<IP-ESP32>/config` pada jaringan lokal. Jika Wi-Fi terputus cukup lama, access point konfigurasi akan aktif kembali.

Isi username/password MQTT jika broker mewajibkannya. Password yang dikosongkan saat menyimpan tidak mengubah password yang tersimpan. Konfigurasi disimpan di NVS ESP32. Access point menggunakan password setup yang tetap; ganti `SETUP_AP_PASSWORD` di `src/main.cpp` sebelum deployment. Halaman konfigurasi HTTP tidak dienkripsi, jadi lakukan konfigurasi hanya pada jaringan tepercaya.

## MQTT dan Home Assistant

- Topic telemetry default: `esp32_sht31/<device_id>/state`
- Topic availability: `esp32_sht31/<device_id>/availability`
- Discovery prefix default: `homeassistant`
- Topic discovery akan dipublikasikan otomatis untuk temperatur dan kelembapan, retained.
- Payload state JSON, contohnya: `{"temperature":23.45,"humidity":50.12}`

Di Home Assistant, aktifkan integrasi **MQTT** dan pastikan broker yang sama terhubung. Setelah firmware berhasil tersambung ke broker, perangkat **ESP32 SHT31** beserta entitas temperatur dan kelembapan akan ditemukan tanpa YAML manual. Topic prefix telemetry dan discovery prefix dapat diubah melalui halaman konfigurasi.

## Troubleshooting

- **Tidak ada sensor:** cek 3V3/GND, SDA/SCL, dan alamat `0x44`/`0x45`; Serial Monitor akan menampilkan pesan jika sensor tidak ditemukan.
- **Tidak tersambung Wi-Fi:** setelah koneksi awal gagal, gunakan access point setup dan perbarui kredensial.
- **Tidak muncul di Home Assistant:** periksa koneksi MQTT, discovery prefix, dan status integrasi MQTT; lihat log Serial pada `115200`.
- **Tidak ada telemetry:** periksa koneksi broker dan kredensial, serta pesan status MQTT di Serial Monitor.
