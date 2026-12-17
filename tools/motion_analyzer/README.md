# Generic Data Logger — 3D EKF & Mechanical Damping Analyzer (Docker)

Tamamen Docker içinde çalışan, **CSV kayıtları** (`motion_XXXX.csv`) ve **canlı MQTT akışı** (`motion/sample`) için ortak **Adapter** mimarili 3D yönelim (Error-State Quaternion EKF) ve mekanik sönümleme (damping) analiz aracı.

Görselleştirme için hazır **Rerun Web Viewer** (`http://localhost:9090`) kullanılır:
- 3D gövde/platform + direk izi + yerçekimi arındırılmış dinamik ivme vektörü
- 2D zaman serileri (Roll/Pitch/Yaw, bias-arındırılmış $\omega$, açısal ivme $\alpha$, 3 ivmeölçer karşılaştırması)
- **Hem CSV hem canlı MQTT modunda ileri-geri sarma (timeline scrubbing)**
- Mekanik damper boyutlandırma raporu ($f_n$, periyot $T$, sönüm oranı $\zeta$, logaritmik azalma $\delta$, RMS, peak-to-peak, $\omega_{\max}$, $\alpha_{\max}$)

## Hızlı Kullanım (Sadece Docker)

### 1. İmajı oluştur ve birim testlerini çalıştır
```bash
cd tools/motion_analyzer
docker compose build
docker run --rm --entrypoint pytest gdl-motion-analyzer:latest -v
```

### 2. Canlı MQTT (ESP32-S2 → Mosquitto → 3D Rerun + Otomatik CSV Arşivi)
Bilgisayar ESP32-S2 AP'sine (`Generic-Data-Logger`, `192.168.4.11`) bağlıyken:
```bash
cd tools/motion_analyzer
docker compose up mosquitto analyzer-mqtt
```
Tarayıcıda logda yazan **`http://localhost:9090/...`** adresini aç.
Canlı akış aynı zamanda `tools/motion_analyzer/data/live_session.csv` dosyasına da kaydedilir.

### 3. Kayıtlı CSV Oynatma ve Analiz
CSV dosyanı `tools/motion_analyzer/data/` içine koy (ör. `motion_0005.csv`), ardından:
```bash
cd tools/motion_analyzer
CSV_FILE=motion_0005.csv docker compose --profile csv up analyzer-csv
```
Tarayıcıda logda yazan **`http://localhost:9090/...`** adresini açarak 3D salınımı ve zaman serilerini ileri-geri sarabilirsin.

### 4. Hızlı Headless Damping Raporu (Tarayıcı açmadan)
```bash
docker run --rm -v "$(pwd)/data:/data" gdl-motion-analyzer:latest \
  csv /data/motion_0005.csv --no-viewer --report-json /data/report.json
```

## Notlar
- Varsayılan EKF modu **6-DoF** (`MPU6050` ivmeölçer + jiroskop). Manyetometre (`LSM303DLHC`) isteğe bağlı `--use-mag` bayrağıyla açılır.
- Bozuk SD karttan gelen `0x00` dolu veya yarım kalmış satırlar güvenli şekilde atlanır ve uyarı olarak raporlanır.
