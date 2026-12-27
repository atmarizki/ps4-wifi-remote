# PS4 WiFi Remote (`.pkg` + GoldHEN `.prx`)

Kendalikan **PS4 HEN (GoldHEN)** langsung dari browser HP di jaringan WiFi yang sama — **tetap aktif meskipun game sedang berjalan!**

## Fitur Utama
- **Kirim Pesan ke Layar PS4**: Muncul sebagai notifikasi PS4 di pojok layar walau sedang bermain game.
- **Kirim Gambar / Foto dari HP**: Pilih foto dari galeri HP (otomatis di-resize ke `128x128 PNG`) untuk tampil sebagai ikon notifikasi di layar PS4.
- **Matikan PS4 (Shutdown)**, **Rest Mode**, dan **Restart** jarak jauh dari HP.
- **Tanpa Install Aplikasi di HP**: Cukup buka `http://<IP-PS4>:8899` di Chrome / Safari HP.
- **Berjalan di Background Saat Main Game**: Menggunakan GoldHEN Plugin (`ps4_wifi_remote.prx`) yang dimuat di `SceShellUI`, dipasang otomatis oleh aplikasi installer `PS4_WiFi_Remote.pkg`.

---

## Struktur Proyek
- `shared/` — Core HTTP Server (`port 8899`), Web UI mobile (`web_ui.h`), kontrol notifikasi & power PS4 (`ps4_control.c`).
- `plugin/` — Source code GoldHEN Plugin (`ps4_wifi_remote.prx`) yang berjalan di background `SceShellUI`.
- `pkg_app/` — Source code aplikasi `.pkg` (`PS4_WiFi_Remote.pkg`) yang menyalin plugin ke `/data/GoldHEN/plugins/` dan mendaftarkannya ke `/data/GoldHEN/plugins.ini`.
- `.github/workflows/build.yml` — Workflow GitHub Actions untuk compile `.prx` dan `.pkg` otomatis di cloud.

---

## Cara Build `.pkg` Otomatis (Tanpa Install Linux / Docker di PC)

1. Buat repository baru di **GitHub** (bisa Private atau Public).
2. Upload seluruh isi folder `ps4-wifi-remote` ke repository tersebut (pastikan folder `.github/workflows/build.yml` ikut ter-upload).
3. Buka tab **Actions** di GitHub → pilih workflow **Build PS4 WiFi Remote (.prx + .pkg)** → klik **Run workflow** (atau otomatis jalan saat push ke `main`).
4. Setelah selesai (centang hijau), download artifact **`PS4-WiFi-Remote-Release`** yang berisi:
   - `PS4_WiFi_Remote.pkg`
   - `ps4_wifi_remote.prx`

---

## Cara Install di PS4 HEN (GoldHEN)

### Cara 1: Menggunakan `.pkg` (Paling Mudah)
1. Copy `PS4_WiFi_Remote.pkg` ke flashdisk USB (format exFAT/FAT32).
2. Colok ke PS4, aktifkan **GoldHEN**, lalu buka **GoldHEN → Package Installer** dan install `PS4_WiFi_Remote.pkg`.
3. Buka aplikasi **PS4 WiFi Remote** sekali dari menu utama PS4.
   - Aplikasi akan otomatis menyalin plugin ke `/data/GoldHEN/plugins/ps4_wifi_remote.prx` dan menambahkannya ke `/data/GoldHEN/plugins.ini`.
   - Di layar akan muncul notifikasi berisi alamat IP PS4 (contoh: `http://192.168.1.50:8899`).
4. Buka **GoldHEN Settings → Plugins Settings → Enable Plugins Loader** (centang / aktifkan).
5. Restart PS4 sekali lalu aktifkan GoldHEN kembali. Setelah itu plugin otomatis aktif setiap kali PS4 menyala dan **tetap berjalan saat main game**.

### Cara 2: Manual via FTP (Jika hanya ingin pakai `.prx`)
1. Copy `ps4_wifi_remote.prx` ke `/data/GoldHEN/plugins/ps4_wifi_remote.prx`.
2. Edit `/data/GoldHEN/plugins.ini`, tambahkan:
   ```ini
   [SceShellUI]
   /data/GoldHEN/plugins/ps4_wifi_remote.prx
   ```
3. Aktifkan **Enable Plugins Loader** di GoldHEN Settings.

---

## Cara Pakai dari HP
1. Pastikan **HP dan PS4 terhubung ke WiFi yang sama**.
2. Buka browser di HP (Chrome / Safari), ketik alamat yang muncul di notifikasi PS4:
   ```
   http://<IP-PS4>:8899
   ```
   *(Cek IP PS4 di: Settings → Network → View Connection Status → IP Address)*
3. Ketik pesan, pilih foto dari galeri (opsional), lalu tekan **Kirim ke PS4**, atau tekan **Matikan PS4 / Rest Mode / Restart**.
