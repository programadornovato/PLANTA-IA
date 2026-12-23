# PLANTA IA 🌱: la planta que te regaña y se riega sola

Planta con inteligencia artificial hecha con **[XiaoZhi ESP32](https://github.com/78/xiaozhi-esp32)** (v2.6.0) y una placa **ESP32-S3 N16R8**.

- 🗣️ Platica contigo por voz (IA en la nube de [xiaozhi.me](https://xiaozhi.me)).
- 💧 Siente la humedad de su tierra y **se riega sola** cuando tiene sed.
- 😤 **Te regaña** si la descuidas (solo de 8 am a 10 pm).
- 👀 Carita animada en la OLED: hojas que se caen con sed, boca que sigue su voz y un tanque con el **% de humedad**.
- 🎤 Se despierta diciendo **"Hi Chi"** o con el botón BOOT.

![Caritas de la pantalla](vista-previa-oled.png)

## 🧰 Materiales

| Componente | Notas |
|---|---|
| ESP32-S3 **N16R8** | 16 MB flash, 8 MB PSRAM |
| OLED 0.96" 128x64 I2C SSD1306 | 4 pines |
| Micrófono INMP441 | Siempre a 3V3 |
| Amplificador MAX98357A + bocina 4–8 Ω | |
| Sensor YL-69 con su módulo | Nunca a 5V |
| Transistor **TIP122** | Darlington NPN: enciende y apaga la bomba |
| Resistencias de 1 kΩ y 10 kΩ | No las confundas: con 10 kΩ en la Base la bomba puede no girar |
| Diodo 1N4007 | También sirve 1N5819 |
| Capacitor electrolítico 470 µF | 10 V o más |
| Mini bomba de agua de 5V + manguera | |
| Cargador USB **5V, 2A o más** | No uses el USB de la computadora |

## 🔌 Conexiones

[![Diagrama](diagrama-planta-ia.png)](https://programadornovato.github.io/PLANTA-IA/diagrama.html)

- 👉 **[Abrir el diagrama interactivo](https://programadornovato.github.io/PLANTA-IA/diagrama.html)**: pasa el ratón sobre un cable para iluminarlo.
- 🎬 **[Ver la presentación animada](https://programadornovato.github.io/PLANTA-IA/Presentacion%20PLANTA%20IA%20ESP32-S3.html)**: conexiones paso a paso. **ENTER** o clic avanza, **←** regresa, **rueda** hace zoom, **0** vista normal, **F** pantalla completa, **H** oculta la ayuda.

También puedes descargar [`diagrama.html`](diagrama.html) y [`Presentacion PLANTA IA ESP32-S3.html`](Presentacion%20PLANTA%20IA%20ESP32-S3.html): funcionan sin internet.

| Componente | Pin | ESP32-S3 |
|---|---|---|
| **OLED** | SDA / SCL / VCC / GND | IO41 / IO42 / 3V3 / GND |
| **INMP441** | WS / SCK / SD | IO4 / IO5 / IO6 |
| | VDD / GND / L/R | 3V3 / GND / GND |
| **MAX98357A** | DIN / BCLK / LRC | IO7 / IO15 / IO16 |
| | Vin / GND | 5V / GND (GAIN y SD sin conectar) |
| **YL-69** (módulo) | AO / VCC / GND | IO1 / **IO18** / GND (DO sin conectar) |
| | 2 pines de la sonda | a la sonda |
| **TIP122** (visto de frente: B, C, E) | Base | IO17, con 1 kΩ en serie |
| | Base a Emisor | 10 kΩ |
| | Colector | negativo de la bomba |
| | Emisor | GND |
| **Bomba** | positivo | 5V |
| **Diodo** | franja / otro lado | 5V / Colector |
| **Capacitor 470 µF** | + / franja | 5V / GND |

> ⚠️ **El YL-69 va a IO18, no a 5V.** IO18 le da 3.3 V solo mientras mide, así la sonda se oxida menos. A 5V dañaría el pin IO1.
>
> ⚠️ La pestaña de metal del TIP122 también es Colector: que no toque ningún cable ni metal. Se queda con cerca de 1 V, así que la bomba recibe unos 4 V.
>
> ⚠️ Entierra solo las puntas de la sonda y mantén el agua lejos de la electrónica.

## ⚡ Grabar el firmware (sin instalar nada)

1. Abre **https://esptool.spacehuhn.com** en Chrome o Edge y pulsa **Connect**.
2. Pulsa **Erase**. Esto borra el WiFi y la calibración guardados en la placa.
3. Dirección **`0x0`**, elige **`PLANTA_IA_firmware_merged_0x0.bin`** y pulsa **Program**.
4. Pulsa **RESET**, conéctate desde el celular a la red **`Xiaozhi-XXXX`** y configura tu WiFi (2.4 GHz).
5. Registra el código de 6 dígitos en **xiaozhi.me** y pega el contenido de [`PROMPT IA.txt`](PROMPT%20IA.txt) en *Configure role*.

**La primera vez, prueba con la manguera dentro de un vaso, no en la maceta.**

## 🎯 El sensor se calibra solo

No tienes que hacer nada: trae valores de fábrica y se va ajustando a tu tierra con el uso. Lo aprendido queda guardado aunque la desconectes.

Si los porcentajes no te cuadran, puedes calibrarlo a mano. Dile: *"Quiero calibrar tu sensor a mano"*. Te pedirá dos cosas:

1. La sonda limpia, seca y al aire.
2. Solo las puntas dentro de un vaso con agua.

## 💬 Qué le puedes decir

- "¿Cómo estás?", "¿Tienes sed?"
- "Riégate 5 segundos", "¡Para el agua!"
- "Apaga el riego automático", "Ya no me regañes"
- "Avísame cuando bajes de 20 por ciento" (cambia el nivel de sed; de fábrica es 30 %)

## 🚿 Cómo decide regarse

1. Mide cada 15 segundos. Con 3 lecturas secas seguidas, tiene sed.
2. Primero te regaña y luego enciende la bomba 3 segundos.
3. Espera 90 segundos a que el agua baje y vuelve a medir.
4. Si después de **3 riegos** la humedad no sube, **deja de regar** y te pide revisar el vaso, la manguera y la sonda. Se reactiva cuando la tierra se humedece o cuando le pides regarse.

Límites para no inundar: máximo 10 segundos por riego y 30 segundos de bomba cada 10 minutos. Si el sensor se desconecta, no riega sola.

## 🛠️ Código fuente

`firmware/` es XiaoZhi ESP32 v2.6.0 con cambios en `firmware/main/boards/bread-compact-wifi/`:

| Archivo | Qué hace |
|---|---|
| `config.h` | Pines, calibración de fábrica y segundos de riego |
| `plant_logic.h` | Reglas de riego, límites de agua y calibración automática |
| `plant_care.h` | Sensor, bomba, regaños y herramientas de voz `self.plant.*` |
| `plant_face.h` | Dibujo de la carita y el tanque de humedad |
| `plant_oled_display.h` | Lleva la carita a la OLED y sincroniza la boca |
| `compact_wifi_board.cc` | Conecta todo a la placa |

### Compilar

Requiere **ESP-IDF `release/v6.1`**. Copia `firmware/` a una ruta corta y fuera de OneDrive, por ejemplo `C:\xz\planta-ia`.

```bash
cp sdkconfig.planta sdkconfig
idf.py build
idf.py merge-bin        # genera build/merged-binary.bin para grabar en 0x0
```

## 📄 Licencia

Basado en [78/xiaozhi-esp32](https://github.com/78/xiaozhi-esp32) (licencia MIT, ver `firmware/LICENSE`).
