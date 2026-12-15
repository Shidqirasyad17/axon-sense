# Axon Sense

Sistem IoT pemantau suhu, kelembapan, dan kualitas udara secara *real-time* berbasis **ESP32** dengan logika keselamatan mandiri di perangkat (*edge-first*) dan **Web Dashboard** via **MQTT over TLS**.

---

## Arsitektur

```text
[DHT22 + MQ-135 + LED + Buzzer + Tombol Fisik]
                     │
                  [ESP32]  ← Logika keselamatan (FSM), WDT, NTP, HMAC-SHA256
                     │
         MQTT over TLS (port 8883, Root CA verified)
                     │
              [MQTT Broker]
                     │
        MQTT over WSS (port 8084)
                     │
          [React Web Dashboard]  ← Pemantauan, grafik, kalibrasi, mute terautentikasi
```

**Keputusan arsitektur utama:**
- **Logika keselamatan berjalan di ESP32, bukan di web.** LED, buzzer, evaluasi ambang batas, dan tombol mute fisik tetap bekerja penuh meskipun web ditutup atau internet terputus.
- **Integritas perintah diverifikasi `HMAC-SHA256` (`device_id` + `ts` + `nonce`).** Setiap perintah dari web (`MUTE`, `CONFIG`, `CALIBRATE`) ditandatangani dengan Web Crypto API dan diverifikasi di ESP32 (`mbedtls`) dengan pengikatan `device_id`, jendela waktu NTP `±30 detik`, serta *ring buffer* 16 nonce terakhir (anti-*replay*). Karena *secret* berada di klien SPA, firmware menambahkan **batas sanity keras** (`temp_max` 10–60 °C, `air_max_pct` 10–95%) dan **kedaluwarsa mute web 5 menit**.
- **Konfirmasi 2 arah & sumber kebenaran konfigurasi:** ESP32 adalah *single source of truth* untuk batas bahaya — nilai dimuat dari **NVS flash (`Preferences`)** saat boot lalu dipublikasikan sebagai pesan *retained* ke `<prefix>/config` agar dashboard langsung sinkron. Perubahan dari web hanya aktif setelah diverifikasi ESP32, disimpan ke NVS, dan dipublikasikan ulang sebagai *retained*. Angka latensi (`ms`) yang tampil di dashboard adalah **latensi *round-trip* perintah web ke `ack` perangkat** (web → broker → ESP32 → broker → web), bukan latensi sensor atau waktu proses internal ESP32.
- **TLS terverifikasi Root CA.** ESP32 menggunakan `WiFiClientSecure` dengan sertifikat **DigiCert Global Root G2** ([include/ca_cert.h](include/ca_cert.h), diverifikasi langsung terhadap `broker.emqx.io:8883`, thumbprint `DF3C24F9BFD666761B268073FE06D1CC8D4F82A4`), bukan `setInsecure()`.

---

## Pinout Hardware (`esp32doit-devkit-v1`)

| Komponen | Pin ESP32 | Keterangan |
| :--- | :--- | :--- |
| **DHT22** (Data) | `GPIO 21` | Sensor suhu & kelembapan |
| **MQ-135** (`AO`) | `GPIO 34` | Analog input (moving average 10 sampel) |
| **LED Hijau** | `GPIO 19` | Indikator `NORMAL` / `CALIBRATING` |
| **LED Merah** | `GPIO 18` | Indikator `WARNING` / `CRITICAL` / `MUTED` |
| **Buzzer** | `GPIO 5` | Alarm suara pada kondisi `CRITICAL` |
| **Tombol Mute** | `GPIO 4` | Active LOW (`INPUT_PULLUP`), debounce 200 ms |

---

## Aturan FSM & Keselamatan

| State | Pemicu | Aksi Perangkat |
| :--- | :--- | :--- |
| **`CALIBRATING`** | Boot pertama kali (jika NVS belum punya baseline) atau saat operator mengirim perintah `CALIBRATE` manual | LED hijau berkedip lambat (1 dtk); mengukur baseline udara bersih MQ-135 selama 60 dtk lalu menyimpannya ke NVS; saat reboot/reconnect berikutnya baseline NVS langsung dipakai agar ruangan berasap tetap memicu alarm |
| **`NORMAL`** | Semua parameter di bawah ambang batas | LED hijau menyala |
| **`WARNING`** | Laju kenaikan suhu `≥ 2.0 °C/mnt` (jendela 60 dtk, **3 sampel berturut-turut**) **atau** kenaikan kualitas udara `≥ 80%` dari batas bahaya | LED merah menyala diam |
| **`CRITICAL`** | Suhu `≥ temp_max` (default `35.0 °C`) **atau** kenaikan kualitas udara `≥ air_max_pct` (default `+80%` di atas baseline) | LED merah + buzzer berkedip/berbunyi (300 ms) |
| **`MUTED`** | Dari `CRITICAL`, ditekan tombol fisik atau perintah `MUTE` yang terverifikasi | Buzzer mati, LED merah berkedip (500 ms) |

**Aturan keluar dari `MUTED`:**
1. **Kedaluwarsa mute web (5 menit):** Mute yang berasal dari web otomatis kedaluwarsa setelah **5 menit** (jika masih `CRITICAL`, alarm berbunyi kembali). Mute dari tombol fisik tidak kedaluwarsa oleh waktu agar tetap menghormati kehadiran fisik di lokasi.
2. **Re-alarm otomatis (eskalasi bahaya):** Jika selama `MUTED` suhu naik `≥ puncak saat mute + 2.0 °C` **atau** kenaikan kualitas udara naik `≥ puncak saat mute + 15%`, alarm otomatis kembali ke `CRITICAL` dan buzzer berbunyi lagi.
3. **Reset aman:** Mute baru di-reset ke `NORMAL` setelah kondisi bertahan di zona `NORMAL` selama **60 detik berturut-turut**.

---

## Kontrak MQTT

Prefix topik diambil dari `MQTT_TOPIC_PREFIX` (`include/secrets.h`) dan `VITE_TOPIC_PREFIX` (`dashboard/.env`).

| Topik | Arah | Retain | Isi |
| :--- | :--- | :--- | :--- |
| `<prefix>/telemetry` | ESP32 → Web (tiap 3 dtk) | Tidak | `device_id`, `temp`, `hum`, `air_pct`, `air_baseline`, `temp_rate`, `state`, `ts`, `cal_remaining` |
| `<prefix>/status` | ESP32 → Web (LWT) | Ya | `{"online": true \| false}` |
| `<prefix>/config` | ESP32 → Web | Ya | `{"device_id": "AxonSense-...", "temp_max": 35.0, "air_max_pct": 80, "air_baseline": 745}` |
| `<prefix>/command` | Web → ESP32 | Tidak | Perintah bertanda tangan HMAC (`device_id`, `action`, `ts`, `nonce`, `sig`, plus `temp_max` & `air_max_pct` untuk `CONFIG`) |
| `<prefix>/ack` | ESP32 → Web | Tidak | Konfirmasi 2 arah (`cmd`, `ok`, `source`: `web`/`button`/`sensor`/`system`/`rejected`, `state`, `ts`, `reason`) |

**Format kanonik tanda tangan `HMAC-SHA256` (terikat ke `device_id`):**
- `MUTE` / `CALIBRATE`: `<device_id>|<action>|<ts>|<nonce>`
- `CONFIG`: `<device_id>|CONFIG|<temp_max_1dp>|<air_max_pct>|<ts>|<nonce>`

---

## Cara Menjalankan

### 1. Firmware ESP32 (PlatformIO)
1. Salin `include/secrets.example.h` menjadi `include/secrets.h`, lalu isi SSID/password Wi-Fi (2.4 GHz), `MQTT_TOPIC_PREFIX`, dan `COMMAND_SECRET`.
2. Build & upload ke ESP32 via PlatformIO:
   ```powershell
   pio run -t upload
   ```
3. Buka Serial Monitor (`115200` baud) untuk memantau koneksi Wi-Fi, NTP, TLS MQTT, dan kalibrasi 60 detik.

### 2. Web Dashboard
1. Salin `dashboard/.env.example` menjadi `dashboard/.env` dan samakan `VITE_TOPIC_PREFIX` serta `VITE_COMMAND_SECRET` dengan `include/secrets.h`.
2. Jalankan dev server:
   ```powershell
   cd dashboard
   npm install
   npm run dev
   ```

---

## Hasil Pengujian Perangkat

| Kondisi Aman (`NORMAL`) | Kondisi Bahaya (`CRITICAL`) |
| :---: | :---: |
| ![Dashboard saat kondisi NORMAL](docs/normal.png) | ![Dashboard saat kondisi CRITICAL](docs/critical.png) |

![Tampilan Dashboard Axon Sense saat kalibrasi & memuat batas NVS 33 °C](docs/dashboard-calibrating.jpg)


https://github.com/user-attachments/assets/8c90e294-04da-4585-afad-d8f9ffffb114



Pengujian dilakukan dalam beberapa sesi uji terpisah pada perangkat **ESP32 DevKit V1** (`device_id: AxonSense-D4E9F4FB59B0`) terhubung ke `broker.emqx.io:8883` (TLS Root CA) dan dashboard lokal (`wss://broker.emqx.io:8084/mqtt`):

| Skenario Uji | Hasil Terukur | Status |
| :--- | :--- | :--- |
| Mute via tombol fisik & reset `NORMAL` 60 dtk | Buzzer mati instan (`21:09:42`), web menerima `ack` tombol fisik; reset kembali ke `NORMAL` di `21:10:48` setelah aman >60 dtk | Lolos |
| Transisi `NORMAL` → `WARNING` → `CRITICAL` (udara) | `+29.4%` (`NORMAL`) → `+68.2%` (`WARNING`, `21:14:17`) → `+106.3%` (`CRITICAL`, `21:14:20`, selang 3 dtk), puncak `+254.1%` | Lolos |
| Mute via web (`HMAC-SHA256` + `device_id`) | Verifikasi HMAC diterima ESP32, **latensi *round-trip* `541–779 ms`** (`779 ms` di `21:14:40`, `563 ms` di `21:55:47`, `541 ms` di `21:59:30`) | Lolos |
| Deteksi putus (*offline watchdog*) & reconnect | Perangkat di-restart: dashboard beralih ke **Alat mati** setelah **`9 detik`** tanpa telemetri (`21:15:15`), lalu tersambung kembali otomatis (`21:15:16`); pada firmware final, reconnect/reboot langsung memakai baseline dari NVS tanpa kalibrasi ulang otomatis | Lolos |
| Kalibrasi baseline MQ-135 (60 dtk) | Kalibrasi awal / manual selesai ~60 detik (`21:15:16` → `21:16:13`), baseline udara bersih terkunci di `745` dan disimpan ke NVS | Lolos |
| Persistensi konfigurasi (NVS) | Batas suhu diubah ke `33 °C` dari web, perangkat di-restart (`21:28`), dan setelah boot tetap memuat `33 °C` dari NVS | Lolos |
| Batas sanity `CONFIG` (`out_of_bounds`) | Perintah bertanda tangan sah dengan `temp_max = 90.0 °C` ditolak ESP32 (`21:52:07`, `ack`: `ok: false`, `reason: "out_of_bounds"`, `ts: 1797346327`) | Lolos |
| Anti-*replay* `nonce` (`replay`) | Pengiriman ulang perintah `CONFIG` dengan `ts` & `nonce` identik ditolak ESP32 (`21:52:08`, `ack`: `ok: false`, `reason: "replay"`, `ts: 1797346328`) | Lolos |
| Jalur laju suhu (`temp_rate ≥ 2.0 °C/mnt`, 3 sampel) | Sampel 1 (`2.20`) & sampel 2 (`2.40`) tetap `NORMAL`; sampel ke-3 (`2.70 °C/mnt`, `air_pct: 21.5%`, `21:53:32`, `ts: 1797346412`) langsung memicu `WARNING` | Lolos |
| Re-alarm eskalasi saat `MUTED` | Mute di puncak udara `5.8%` (`21:55:47`); saat udara naik ke `21.0%` (`≥ 5.8% + 15%`, `21:59:17`), alarm otomatis aktif kembali ke `CRITICAL` | Lolos |
| Kedaluwarsa mute web (5 menit) | Mute via web pada `21:59:30` dalam kondisi `CRITICAL` (`temp_max = 25 °C`); tepat 5 menit kemudian (`~22:04:30`) buzzer otomatis aktif kembali | Lolos |

> *Catatan latensi:* Latensi *round-trip* **`541–779 ms`** adalah rentang yang wajar karena trafik perintah dan `ack` melewati broker publik di internet (`broker.emqx.io`), bukan broker lokal di jaringan LAN.

**Cuplikan log Serial Monitor (kalibrasi → eskalasi → mute via web):**

```text
Kalibrasi selesai! Baseline udara bersih: 745
{"device_id":"AxonSense-D4E9F4FB59B0","temp":27.1,"hum":84.1,"air_pct":0.0,"air_baseline":745,"temp_rate":0.10,"state":"NORMAL","ts":1797344015}
{"device_id":"AxonSense-D4E9F4FB59B0","temp":27.0,"hum":85.2,"air_pct":29.4,"air_baseline":745,"temp_rate":-0.10,"state":"NORMAL","ts":1797344054}
{"device_id":"AxonSense-D4E9F4FB59B0","temp":27.0,"hum":84.6,"air_pct":68.2,"air_baseline":745,"temp_rate":-0.10,"state":"WARNING","ts":1797344057}
{"device_id":"AxonSense-D4E9F4FB59B0","temp":27.0,"hum":84.6,"air_pct":106.3,"air_baseline":745,"temp_rate":-0.10,"state":"CRITICAL","ts":1797344060}
{"device_id":"AxonSense-D4E9F4FB59B0","temp":27.0,"hum":85.0,"air_pct":254.1,"air_baseline":745,"temp_rate":0.00,"state":"CRITICAL","ts":1797344078}
Alarm di-mute (web). Peak -> Temp: 27.0 C, Udara: 254.1%
{"device_id":"AxonSense-D4E9F4FB59B0","temp":27.0,"hum":85.0,"air_pct":254.1,"air_baseline":745,"temp_rate":0.00,"state":"MUTED","ts":1797344080}
```

**Cuplikan log Serial pengujian keamanan (`out_of_bounds`, `replay`) & jalur laju suhu (3 sampel berturut-turut):**

```text
CONFIG ditolak (out of bounds): TempMax=90.0, AirMaxPct=80
Batas diperbarui & disimpan ke NVS -> TempMax: 35.0 C, AirMaxPct: 80%
Command ditolak: replay nonce terdeteksi.
...
{"device_id":"AxonSense-D4E9F4FB59B0","temp":28.8,"hum":84.6,"air_pct":20.3,"air_baseline":868,"temp_rate":2.20,"state":"NORMAL","ts":1797346406}
{"device_id":"AxonSense-D4E9F4FB59B0","temp":29.0,"hum":83.1,"air_pct":21.1,"air_baseline":868,"temp_rate":2.40,"state":"NORMAL","ts":1797346409}
{"device_id":"AxonSense-D4E9F4FB59B0","temp":29.3,"hum":81.7,"air_pct":21.5,"air_baseline":868,"temp_rate":2.70,"state":"WARNING","ts":1797346412}
```

---

## Batasan Sistem & Threat Model (Catatan Jujur)

1. **Integritas perintah vs. *secret* di klien (SPA tanpa backend):** Integritas perintah diverifikasi `HMAC-SHA256` (terikat ke `device_id`, `ts ±30 dtk`, dan 16 *nonce* anti-*replay*), namun karena `COMMAND_SECRET` berada di bundel JavaScript klien (dan flash firmware), HMAC tidak melindungi dari penyerang yang membaca bundel DevTools atau mengekstrak flash. Risiko ini dimitigasi di sisi perangkat melalui **batas sanity keras** (`temp_max` 10–60 °C, `air_max_pct` 10–95%; perintah di luar batas ditolak & dicatat) dan **kedaluwarsa mute web 5 menit** sehingga alarm tidak pernah bisa dimatikan permanen dari jarak jauh.
2. **Telemetri bersifat publik pada broker publik:** Selama memakai `broker.emqx.io`, siapa pun yang mengetahui nama topik dapat membaca data telemetri. Tidak ada data sensitif yang dikirim di telemetri. Kode sudah mendukung `MQTT_USER` / `MQTT_PASS` untuk migrasi langsung ke broker privat ber-autentikasi.
3. **Karakteristik sensor MQ-135 (bukan detektor asap khusus & bukan ppm):** MQ-135 adalah sensor **kualitas udara umum** yang bereaksi terhadap berbagai gas/VOC (NH₃, alkohol, benzena, CO₂, uap/asap), bukan detektor asap kebakaran khusus seperti MQ-2 atau sensor optik (*photoelectric*). Nilainya ditampilkan sebagai persentase relatif di atas baseline ruangan (`air_pct`), bukan konsentrasi ppm absolut. Sensor MQ-135 baru membutuhkan pemanasan (*burn-in*) hingga **24 jam** agar pembacaan benar-benar stabil.
4. **Riwayat kejadian bersifat sementara (*in-memory*):** Daftar di menu **Riwayat** hanya tersimpan selama tab browser terbuka (maksimal 50 entri) dan akan tereset saat halaman dimuat ulang — bukan penyimpanan log permanen.

---

## Lisensi

Dirilis di bawah [MIT License](LICENSE).
