#!/usr/bin/env python3
"""
GhostBuddy - ponte de notificacoes do PC (Linux) para o ESP32 pelo USB.

Escuta as notificacoes da area de trabalho (D-Bus org.freedesktop.Notifications,
as mesmas que aparecem no canto da tela) e manda cada uma para o GhostBuddy.
Tambem acerta a hora do ESP32 pelo relogio do PC quando conecta.

Requisitos:  pip install pyserial      (e o programa dbus-monitor, que ja vem no Linux)
Uso:
    python3 notify_bridge.py                      # acha a porta sozinho
    python3 notify_bridge.py --port /dev/ttyUSB0
    python3 notify_bridge.py --ignore Spotify --ignore "Network Manager"
    python3 notify_bridge.py --send "Titulo" "Texto"   # manda uma notificacao de teste e sai

Se der "Permission denied" na porta:  sudo usermod -aG dialout $USER  (e saia/entre na sessao)
"""
import argparse
import glob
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


def find_port():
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
    threading.Thread(target=dbus_notifications, args=(q,), daemon=True).start()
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
