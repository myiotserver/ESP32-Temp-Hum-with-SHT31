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
   Platform Espressif 32 dipatok ke versi `6.11.0` agar dependensi Python dan toolchain yang digunakan konsisten.
3. Sambungkan ESP32 melalui USB dan pilih port serial yang sesuai.
4. Jalankan **PlatformIO: Build**, lalu **PlatformIO: Upload**.
5. Buka **PlatformIO: Monitor** pada baud rate `115200`.

Library yang digunakan: Adafruit SHT31, PubSubClient, dan ArduinoJson.

## Konfigurasi Wi-Fi dan MQTT

Pada boot pertama (atau jika Wi-Fi yang tersimpan tidak dapat tersambung), ESP32 membuat access point:

- SSID: `ESP32-SHT31-XXXXXX` (akhiran berbeda untuk setiap perangkat)
- Password: `sht31setup`
- Halaman konfigurasi: `http://192.168.4.1/config`

Sambungkan ponsel/komputer ke access point tersebut dan buka halaman konfigurasi. Tekan **Scan Wi-Fi**, pilih jaringan dari daftar (diurutkan berdasarkan sinyal, beserta RSSI dan status proteksi), lalu isi password Wi-Fi dan host/port broker MQTT. SSID terpilih otomatis mengisi kolom SSID; kolom ini tetap dapat diisi manual untuk hidden SSID. Jika scan gagal atau daftar kosong, gunakan tombol scan kembali. Hasil dibatasi hingga 50 access point; SSID duplikat digabung pada daftar. Halaman membutuhkan JavaScript untuk scan, sedangkan input manual tetap tersedia tanpa JavaScript.

Simpan konfigurasi untuk me-restart ESP32 dan bergabung ke Wi-Fi. Setelah itu halaman konfigurasi juga tersedia di `http://<IP-ESP32>/config` pada jaringan lokal. Jika Wi-Fi terputus cukup lama, access point konfigurasi akan aktif kembali.

Isi username/password MQTT jika broker mewajibkannya. Password yang dikosongkan saat menyimpan tidak mengubah password yang tersimpan. Konfigurasi disimpan di NVS ESP32. Access point menggunakan password setup yang tetap; ganti `SETUP_AP_PASSWORD` di `src/main.cpp` sebelum deployment. Halaman konfigurasi HTTP tidak dienkripsi, jadi lakukan konfigurasi hanya pada jaringan tepercaya.

## MQTT dan Home Assistant

- Topic telemetry default: `esp32_sht31/<device_id>/state`
- Topic availability: `esp32_sht31/<device_id>/availability`
- Discovery prefix default: `homeassistant`
- Topic discovery akan dipublikasikan otomatis untuk temperatur dan kelembapan, retained.
- Payload state JSON, contohnya: `{"temperature":23.45,"humidity":50.12}`

Di Home Assistant, aktifkan integrasi **MQTT** dan pastikan broker yang sama terhubung. Setelah firmware berhasil tersambung ke broker, perangkat **ESP32-Dev-xxxxxx** beserta entitas temperatur, kelembapan, dan tombol **Aktifkan AP konfigurasi** akan ditemukan tanpa YAML manual. Topic prefix telemetry dan discovery prefix dapat diubah melalui halaman konfigurasi.

### Mengaktifkan AP dari Home Assistant

Tekan **Aktifkan AP konfigurasi** pada perangkat di Home Assistant. ESP32 mengaktifkan AP setup selama **10 menit** dalam mode AP+STA, sehingga koneksi Wi-Fi/MQTT tetap tersedia. Sambungkan ponsel/komputer ke `ESP32-SHT31-XXXXXX`, gunakan password setup, lalu buka `http://192.168.4.1/config`. Tombol tidak membuka browser atau mengganti jaringan ponsel secara otomatis. Saat masih berada pada jaringan lokal yang sama, halaman konfigurasi juga dapat dibuka melalui tautan konfigurasi perangkat di Home Assistant (IP STA).

Setiap penekanan memperpanjang waktu AP menjadi 10 menit dari perintah terakhir. Setelah timeout, AP ditutup jika STA tersambung. Jika STA putus, AP tetap tersedia sebagai fallback. Simpan konfigurasi akan me-restart perangkat.

| Fungsi | Topic / payload |
| --- | --- |
| Discovery tombol (retained) | `<discovery_prefix>/button/<device_id>/setup_ap/config` |
| Aktifkan AP | `<topic_prefix>/setup_ap/set`, payload `ON` |
| Tutup AP lebih awal | `<topic_prefix>/setup_ap/set`, payload `OFF` |

Kirim command dengan **retain: false**. Tombol discovery sudah menggunakan pengaturan ini. Command manual yang retained akan diterima lagi setiap ESP32 subscribe setelah reconnect; hapus retained command lama jika pernah dibuat. Perintah MQTT membutuhkan ESP32 terhubung ke broker. `OFF` tidak menutup AP fallback ketika STA terputus.

Fitur ini membuka akses konfigurasi melalui radio Wi-Fi selama jendela setup. Batasi publish ke topic command melalui ACL broker dan gunakan password AP setup yang sesuai lingkungan. Halaman HTTP tetap tidak dienkripsi.

Referensi skema tombol: [Home Assistant MQTT button](https://www.home-assistant.io/integrations/button.mqtt/).

## Troubleshooting

- **`nvs_open failed: NOT_FOUND`:** pada firmware lama, namespace `sht31mon` dibuka read-only sebelum pernah dibuat. Firmware sekarang membuka namespace read-write dan memeriksa hasilnya. Pesan ini sendiri bukan bukti penyebab reset; tidak perlu langsung menghapus flash/NVS.
- **SSID setup tidak muncul / boot berulang:** periksa urutan log `[BOOT]`, `[NVS]`, `[WiFi]`, `[AP]`, `[HTTP]`, dan `[I2C]` pada `115200`. Firmware memulai AP/web server sebelum inisialisasi sensor. Jika Wi-Fi tersimpan berhasil tersambung, AP memang dinonaktifkan; gunakan IP STA yang tercetak. Jika boot berulang, simpan log lengkap dari reset ke reset, termasuk `Brownout`, `Guru Meditation`, atau watchdog bila ada. Untuk isolasi hardware, matikan daya sebelum melepas SHT31, lalu uji dengan board saja dan catu USB/kabel yang diketahui baik.
- **Tidak ada sensor:** cek 3V3/GND, SDA/SCL, dan alamat `0x44`/`0x45`; Serial Monitor akan menampilkan pesan jika sensor tidak ditemukan.
- **Tidak tersambung Wi-Fi:** setelah koneksi awal gagal, gunakan access point setup dan perbarui kredensial.
- **Tidak muncul di Home Assistant:** periksa koneksi MQTT, discovery prefix, dan status integrasi MQTT; lihat log Serial pada `115200`.
- **Tidak ada telemetry:** periksa koneksi broker dan kredensial, serta pesan status MQTT di Serial Monitor.
- **`Failed to install Python dependencies into penv`:** pastikan `platformio.ini` memakai `platform = espressif32@6.11.0`, lalu jalankan kembali **PlatformIO: Build**.
