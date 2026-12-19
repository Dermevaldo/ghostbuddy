# GhostBuddy

Um amiguinho de mesa com **ESP32 DevKit V1** e **display OLED 0,96" (SSD1306, I2C; o 1,3" SH1106 também funciona no firmware)**. Ele mostra:

- uma **carinha de fantasma animada**, que pisca, olha pros lados, se assusta com notificações e fica com sono à noite;
- **hora** pela internet (NTP) e **data** em português;
- **clima** da sua cidade pela [Open-Meteo](https://open-meteo.com), grátis e sem chave;
- **notificações do PC** (Linux) pelo USB, ou de qualquer coisa da rede por HTTP.

![Case](docs/previa-case.png)

## Estrutura
| Pasta | O que tem |
|-------|-----------|
| `firmware/ghostbuddy/` | Sketch Arduino (`ghostbuddy.ino`; o código fica em `ghostbuddy_app.cpp`) |
| `pc/` | `notify_bridge.py`, que manda as notificações do Linux pro ESP32, e um serviço systemd |
| `case/` | Case pra impressão 3D: 3MF pronto pra Bambu Lab A1 e os STLs |
| `case/scripts/` | Script Python que gera o case (manifold3d) |

## Firmware
1. Arduino IDE com a placa **esp32 (Espressif)**. URL do gerenciador de placas:
   `https://raw.githubusercontent.com/espressif/arduino-esp32/gh-pages/package_esp32_index.json`
2. Bibliotecas: **U8g2** (olikraus) e **ArduinoJson** v7.
3. Copie `firmware/ghostbuddy/config.example.h` para `config.h` e preencha o Wi-Fi (2.4 GHz), a cidade e as coordenadas.
4. Placa **ESP32 Dev Module** → Upload.

Ligação: VCC→3V3, GND→GND, SCL→GPIO22, SDA→GPIO21. O botão **BOOT** troca de tela.

## Notificações do PC
**Windows**
```powershell
pip install pyserial winrt-runtime winrt-Windows.UI.Notifications winrt-Windows.UI.Notifications.Management winrt-Windows.Foundation winrt-Windows.Foundation.Collections winrt-Windows.ApplicationModel
python pc\notify_bridge.py                 # acha a porta COM sozinho
python pc\notify_bridge.py --send "Oi" "Teste"
```
Na primeira vez, o Windows pede permissão pra ler as notificações. Se negar, libere em
Configurações > Privacidade e segurança > Notificações.

**Linux**
```bash
pip install pyserial
python3 pc/notify_bridge.py
python3 pc/notify_bridge.py --send "Oi" "Teste"
```
Protocolo serial (115200): `NOTIFY|app|titulo|texto` e `TIME|<epoch>`.
Pela rede: `http://<ip-do-esp32>/notify?app=X&title=Y&body=Z`.

## Case (impressão 3D)
- Caixa de 64 × 46 × 32 mm, com o display no centro da tampa e o USB saindo reto pela lateral.
- 2 peças, sem suporte, uma cor só. A tampa imprime de cabeça pra baixo (o arquivo já vem virado).
- Fecha com 4 parafusos M3 de ~10 mm.
- A tampa é feita pro módulo OLED 0,96" comum (placa 27,3 × 27,8 mm, pinos do lado da entrada dos trilhos). Para outro tamanho, mude OW/OH/MY em case/scripts/case.py.

![Corte da tampa](docs/corte-tampa.png)
