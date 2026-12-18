#!/usr/bin/env python3
"""
GhostBuddy - ponte de notificacoes do PC (Windows ou Linux) para o ESP32 pelo USB.

Escuta as notificacoes da area de trabalho (as mesmas que aparecem no canto da tela)
e manda cada uma para o GhostBuddy. Tambem acerta a hora do ESP32 pelo relogio do PC.

Requisitos:
  Windows:  pip install pyserial winrt-runtime winrt-Windows.UI.Notifications ^
                winrt-Windows.UI.Notifications.Management winrt-Windows.Foundation ^
                winrt-Windows.Foundation.Collections winrt-Windows.ApplicationModel
            e permitir: Configuracoes > Privacidade e seguranca > Notificacoes >
            "Permitir que aplicativos acessem suas notificacoes" (o Windows pergunta na 1a vez)
  Linux:    pip install pyserial   (usa o dbus-monitor, que ja vem no sistema)
Uso:
    python notify_bridge.py                       # acha a porta sozinho
    python notify_bridge.py --port COM3           # Windows
    python3 notify_bridge.py --port /dev/ttyUSB0  # Linux
    python3 notify_bridge.py --ignore Spotify --ignore "Network Manager"
    python3 notify_bridge.py --send "Titulo" "Texto"   # manda uma notificacao de teste e sai

Linux, "Permission denied" na porta:  sudo usermod -aG dialout $USER  (e saia/entre na sessao)
Windows, porta ocupada: feche o Monitor Serial da Arduino IDE.
"""
import argparse
import asyncio
import glob
import os
import queue
import re
import subprocess
import sys
import threading
import time

try:
    import serial
except ImportError:
    sys.exit("Falta o pyserial:  pip install pyserial")


IS_WINDOWS = os.name == "nt"
USB_CHIPS = ("CP210", "CH340", "CH910", "USB-SERIAL", "USB SERIAL", "UART", "SILICON LABS", "WCH")


def find_port():
    try:
        from serial.tools import list_ports
        ports = list(list_ports.comports())
        for p in ports:                                   # prefere os chips USB-serial do ESP32
            desc = f"{p.description} {p.manufacturer or ''}".upper()
            if any(c in desc for c in USB_CHIPS):
                return p.device
        if ports and not IS_WINDOWS:
            return sorted(p.device for p in ports if "USB" in p.device or "ACM" in p.device)[0]
    except Exception:
        pass
    ports = sorted(glob.glob("/dev/ttyUSB*") + glob.glob("/dev/ttyACM*"))
    return ports[0] if ports else None


def clean(s, n):
    s = (s or "").replace("|", "/").replace("\r", " ").replace("\n", " ")
    s = re.sub(r"<[^>]+>", "", s)          # tira tags HTML que alguns apps mandam
    s = re.sub(r"\s+", " ", s).strip()
    return s[:n]


class Board:
    """Conexao serial que se reconecta sozinha se o cabo sair."""

    def __init__(self, port):
        self.port_arg = port
        self.ser = None
        self.lock = threading.Lock()

    def ensure(self):
        if self.ser and self.ser.is_open:
            return True
        port = self.port_arg or find_port()
        if not port:
            return False
        try:
            s = serial.Serial()
            s.port, s.baudrate, s.timeout = port, 115200, 0.2
            s.dtr = False                       # nao reinicia o ESP32 ao abrir a porta
            s.rts = False
            s.open()
            self.ser = s
            print(f"[ok] conectado em {port}")
            self.send_line(f"TIME|{int(time.time())}")
            return True
        except Exception as e:
            print(f"[..] nao abriu {port}: {e}")
            self.ser = None
            return False

    def send_line(self, line):
        with self.lock:
            try:
                self.ser.write((line + "\n").encode("utf-8"))
                self.ser.flush()
                return True
            except Exception as e:
                print(f"[!!] erro ao enviar: {e}")
                try:
                    self.ser.close()
                except Exception:
                    pass
                self.ser = None
                return False

    def notify(self, app, title, body):
        if not self.ensure():
            return False
        return self.send_line(f"NOTIFY|{clean(app, 40)}|{clean(title, 80)}|{clean(body, 240)}")

    def reader(self):
        while True:
            if not self.ensure():
                time.sleep(2)
                continue
            try:
                line = self.ser.readline().decode("utf-8", "replace").strip()
                if line.startswith(("WIFI|", "PONG|")):
                    print(f"[esp32] {line}")
                    if line.startswith("PONG|"):          # placa reiniciou: manda a hora de novo
                        self.send_line(f"TIME|{int(time.time())}")
            except Exception:
                self.ser = None
                time.sleep(1)


def parse_dbus_lines(lines, out_q):
    """Extrai (app, icone, titulo, texto) de cada chamada Notify na saida do dbus-monitor."""
    strings, inside, partial = [], False, None
    for line in lines:
        if "member=Notify" in line:
            strings, inside, partial = [], True, None
            continue
        if not inside:
            continue
        if partial is not None:                      # texto com quebra de linha
            if line.rstrip("\n").endswith('"'):
                strings.append(partial + " " + line.rstrip("\n")[:-1])
                partial = None
            else:
                partial += " " + line.rstrip("\n")
                continue
        else:
            m = re.match(r'\s*string "(.*)"\s*$', line)
            if m:
                strings.append(m.group(1))
            else:
                m = re.match(r'\s*string "(.*)$', line)
                if m:
                    partial = m.group(1)
                    continue
                if strings and not re.match(r"\s*(uint32|int32)", line):
                    inside = False                    # passou dos campos que interessam
        # ordem: app_name, app_icon, summary, body
        if len(strings) == 4:
            out_q.put([x.replace('\\"', '"') for x in strings])
            strings, inside = [], False


def dbus_notifications(out_q):
    cmd = ["dbus-monitor", "--session",
           "type='method_call',interface='org.freedesktop.Notifications',member='Notify'"]
    while True:
        p = subprocess.Popen(cmd, stdout=subprocess.PIPE, text=True, errors="replace")
        parse_dbus_lines(p.stdout, out_q)
        print("[..] dbus-monitor parou; reiniciando em 3 s")
        time.sleep(3)


def windows_notifications(out_q):
    """Le as notificacoes do Windows (Central de Acoes) por consulta a cada segundo."""
    try:
        from winrt.windows.ui.notifications.management import (
            UserNotificationListener, UserNotificationListenerAccessStatus)
        from winrt.windows.ui.notifications import NotificationKinds, KnownNotificationBindings
    except ImportError:
        try:
            from winsdk.windows.ui.notifications.management import (
                UserNotificationListener, UserNotificationListenerAccessStatus)
            from winsdk.windows.ui.notifications import NotificationKinds, KnownNotificationBindings
        except ImportError:
            print("[!!] Faltam os pacotes do Windows. Rode:")
            print("     pip install winrt-runtime winrt-Windows.UI.Notifications "
                  "winrt-Windows.UI.Notifications.Management winrt-Windows.Foundation "
                  "winrt-Windows.Foundation.Collections winrt-Windows.ApplicationModel")
            os._exit(1)

    async def run():
        cur = getattr(UserNotificationListener, "current", None)
        listener = cur if cur is not None and not callable(cur) else UserNotificationListener.get_current()
        status = await listener.request_access_async()
        if status != UserNotificationListenerAccessStatus.ALLOWED:
            print("[!!] O Windows negou acesso as notificacoes.")
            print("     Va em Configuracoes > Privacidade e seguranca > Notificacoes e permita")
            print("     'Acesso a notificacoes' para aplicativos. Depois rode de novo.")
            os._exit(1)
        print("[ok] acesso as notificacoes do Windows liberado")
        seen = None
        while True:
            try:
                items = await listener.get_notifications_async(NotificationKinds.TOAST)
                ids = set()
                for n in items:
                    ids.add(n.id)
                    if seen is None or n.id in seen:
                        continue
                    try:
                        app = n.app_info.display_info.display_name
                    except Exception:
                        app = "Windows"
                    texts = []
                    try:
                        tg = getattr(KnownNotificationBindings, "toast_generic", None)
                        if tg is None or callable(tg):
                            tg = KnownNotificationBindings.get_toast_generic()
                        binding = n.notification.visual.get_binding(tg)
                        if binding:
                            texts = [t.text for t in binding.get_text_elements()]
                    except Exception:
                        pass
                    title = texts[0] if texts else ""
                    body = " ".join(texts[1:])
                    out_q.put([app, "", title, body])
                seen = ids                       # na 1a vez so marca as antigas, sem enviar
            except Exception as e:
                print(f"[..] erro lendo notificacoes: {e}")
            await asyncio.sleep(1)

    asyncio.run(run())


def main():
    ap = argparse.ArgumentParser(description="Notificacoes do PC no GhostBuddy")
    ap.add_argument("--port", help="porta serial (ex.: /dev/ttyUSB0)")
    ap.add_argument("--ignore", action="append", default=[], help="nome de app para ignorar (pode repetir)")
    ap.add_argument("--send", nargs="+", metavar=("TITULO", "TEXTO"), help="envia uma notificacao de teste e sai")
    a = ap.parse_args()

    board = Board(a.port)
    if a.send:
        if not board.ensure():
            sys.exit("Nao achei o ESP32 no USB.")
        board.notify("Teste", a.send[0], " ".join(a.send[1:]))
        time.sleep(0.5)
        print("enviado")
        return

    threading.Thread(target=board.reader, daemon=True).start()
    q = queue.Queue()
    source = windows_notifications if IS_WINDOWS else dbus_notifications
    threading.Thread(target=source, args=(q,), daemon=True).start()
    ignore = {i.lower() for i in a.ignore}
    print("Escutando notificacoes... (Ctrl+C para sair)")
    last = None
    while True:
        app, _icon, title, body = (q.get() + ["", "", "", ""])[:4]
        if app.lower() in ignore or (app, title, body) == last:
            continue
        last = (app, title, body)
        ok = board.notify(app or "PC", title, body)
        print(f"[{'->' if ok else 'xx'}] {app}: {title}")


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        pass
