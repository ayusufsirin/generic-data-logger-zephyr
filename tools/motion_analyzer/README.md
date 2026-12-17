# Generic Data Logger — 3D EKF & Mechanical Damping Analyzer (Docker)

Tamamen Docker içinde çalışan, **CSV kayıtları** (`motion_XXXX.csv`) ve **canlı MQTT akışı** (`motion/sample`) için ortak **Adapter** mimarili 3D yönelim (Error-State Quaternion EKF), 3D salınım pozisyonu (*Heave / Sway / Surge*) ve mekanik sönümleme (*damping*) analiz aracı.

Görselleştirme için hazır **Rerun Web Viewer** kullanılır:
- **Tarayıcı adresi (her iki modda aynı):**
  `http://localhost:9090/?url=rerun%2Bhttp%3A%2F%2Flocalhost%3A9876%2Fproxy`
- **3D Sahne:** Dönen ve 3D öteleme yapan gövde/direk + turkuaz 3D salınım yolu (`world/position_path`) + dinamik ivme vektörü
- **2D Zaman Serileri:** Roll/Pitch/Yaw, 3D salınım yer değiştirmesi (`Surge X / Sway Y / Heave Z`), açısal hız ($\omega$), açısal ivme ($\alpha$), canlı damping metrikleri ve 3 ivmeölçer karşılaştırması
- **İleri-Geri Sarma:** Hem kayıtlı CSV hem canlı MQTT modunda timeline üzerinden kare kare geri/ileri sarma
- **Mekanik Damper Raporu:** Baskın frekans ($f_n$), periyot ($T$), sönüm oranı ($\zeta$), logaritmik azalma ($\delta$), RMS, peak-to-peak, $\omega_{\max}$ ve $\alpha_{\max}$

---

## Kurulum ve Test (İlk Seferde)

```bash
cd tools/motion_analyzer
docker compose build
docker run --rm --entrypoint pytest gdl-motion-analyzer:latest -v
```

---

## Canlı MQTT ↔ CSV Oynatma Arasında Geçiş

İki mod aynı `9090 / 9876` portlarını kullandığı için mod değiştirirken önce çalışan servisi durdurup diğerini başlat:

### Canlı MQTT'ye Geç (ESP32-S2 → Mosquitto → 3D Rerun)
Bilgisayar ESP32-S2 AP'sine (`Generic-Data-Logger`, `192.168.4.11`) bağlıyken:
```bash
cd tools/motion_analyzer
docker compose --profile csv down
docker compose up -d mosquitto analyzer-mqtt
```
- Tarayıcıda **`F5`** yap (`http://localhost:9090/?url=rerun%2Bhttp%3A%2F%2Flocalhost%3A9876%2Fproxy`).
- Canlı logları izlemek için: `docker compose logs -f analyzer-mqtt`
- Canlı akış aynı zamanda otomatik olarak zaman damgalı `tools/motion_analyzer/data/live_YYYYMMDD_HHMMSS.csv` dosyasına kaydedilir (eski kayıtlar ezilmez).
- Bellek koruması: konteyner `mem_limit: 512m` ve Rerun `server_memory_limit: 128MiB` ile sınırlıdır.

### Kayıtlı CSV Oynatmaya Geç
Oynatmak istediğin CSV dosyasını `tools/motion_analyzer/data/` içine koy (ör. `motion_0005.csv` veya canlı oturumdan kaydedilen `live_session.csv`):
```bash
cd tools/motion_analyzer
docker compose --profile csv down
CSV_FILE=motion_0005.csv docker compose --profile csv up analyzer-csv
```
Tarayıcıda **`F5`** yap — tüm kayıt anında yüklenir, alttaki timeline çubuğundan ileri-geri sarabilirsin.

### Her Şeyi Kapat
```bash
cd tools/motion_analyzer
docker compose --profile csv down
```

---

## Hızlı Headless Damping Raporu (Tarayıcı Açmadan)

```bash
cd tools/motion_analyzer
docker run --rm -v "$(pwd)/data:/data" gdl-motion-analyzer:latest \
  csv /data/motion_0005.csv --no-viewer --report-json /data/report.json
```

---

## Faydalı Bayraklar ve Fiziksel Notlar
- **6-DoF varsayılan:** Ana sensör `MPU6050` (accel + gyro). Manyetometre (`LSM303DLHC`) isteğe bağlı `--use-mag` ile açılır.
- **3D Pozisyon Yolu (Drift'siz Salınım):** Saf IMU ile GPS gibi mutlak konum çift integralde hızla kaydığı için burada denizcilik standardı yüksek-geçiren + sızıntılı (*leaky*) çift entegratör kullanılır. Periyodik salınımı (*heave/sway/surge*) yakalar, durunca merkeze geri döner. Sadece yerinde dönme görmek istersen `--no-position` ekle.
- **Bozuk SD Kart Toleransı:** `0x00` dolu veya yarım kalmış CSV satırları çökmeden atlanır ve uyarı olarak raporlanır.
