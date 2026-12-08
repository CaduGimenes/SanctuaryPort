import json
import os
import socket
import struct
import sys
import threading
import time
import uuid
from pathlib import Path

# The SanctuaryPort application on Discord (its id is public, it names the activity).
CLIENT_ID = '1579939429244477533'
RETRY_SECONDS = 15
JOIN_SECONDS = 3
POLL_SECONDS = 0.1
READ_SECONDS = 5
WINDOWS = sys.platform == 'win32'
HEADER = struct.Struct('<II')
HANDSHAKE, FRAME, CLOSE, PING, PONG = range(5)

SAVE_KEY = 0x305F92D82EC9A01B
LANG_PACKS = {
    '17': 'ptBR', '1': 'enUS', '20': 'esMX', '3': 'esES', '4': 'deDE',
    '5': 'itIT', '8': 'ruRU', '16': 'plPL', '18': 'enGB',
}
# Diablo III class GBID (33x hash of internal class name) -> Bnet_Classes.stl hash & English fallback
CLASS_INFO = {
    0x4FB91EE2: (0xC02AFEC2, 'Barbarian'),
    0xBE27DC19: (0x35ED3FF9, 'Crusader'),
    0xC88B9649: (0xD24FDA09, 'Demon Hunter'),
    0x003DAC15: (0x002C1FF5, 'Monk'),
    0x8D4D94ED: (0xE1B6ECCD, 'Necromancer'),
    0x0343C22A: (0x0D0805EA, 'Witch Doctor'),
    0x1D4681B1: (0xD2A16D91, 'Wizard'),
}
LOCALE_TEXT = {
    'ptBR': {'lvl': 'Nível', 'para': 'Excelência', 'act': 'Ato', 'hc': 'Hardcore', 'adv': 'Modo Aventura', 'menu': 'Menu Principal'},
    'enUS': {'lvl': 'Level', 'para': 'Paragon', 'act': 'Act', 'hc': 'Hardcore', 'adv': 'Adventure Mode', 'menu': 'Main Menu'},
    'enGB': {'lvl': 'Level', 'para': 'Paragon', 'act': 'Act', 'hc': 'Hardcore', 'adv': 'Adventure Mode', 'menu': 'Main Menu'},
    'esMX': {'lvl': 'Nivel', 'para': 'Paragón', 'act': 'Acto', 'hc': 'Incondicional', 'adv': 'Modo Aventura', 'menu': 'Menú Principal'},
    'esES': {'lvl': 'Nivel', 'para': 'Leyenda', 'act': 'Acto', 'hc': 'Incondicional', 'adv': 'Modo Aventura', 'menu': 'Menú Principal'},
    'frFR': {'lvl': 'Niveau', 'para': 'Parangon', 'act': 'Acte', 'hc': 'Extrême', 'adv': 'Mode Aventure', 'menu': 'Menu Principal'},
    'deDE': {'lvl': 'Stufe', 'para': 'Paragon', 'act': 'Akt', 'hc': 'Hardcore', 'adv': 'Abenteuermodus', 'menu': 'Hauptmenü'},
    'itIT': {'lvl': 'Livello', 'para': 'Eccellenza', 'act': 'Atto', 'hc': 'Hardcore', 'adv': 'Modalità Avventura', 'menu': 'Menu Principale'},
    'plPL': {'lvl': 'Poziom', 'para': 'Mistrzostwo', 'act': 'Akt', 'hc': 'Hardcore', 'adv': 'Tryb Przygodowy', 'menu': 'Menu Główne'},
    'ruRU': {'lvl': 'Уровень', 'para': 'Совершенствование', 'act': 'Акт', 'hc': 'Героический', 'adv': 'Режим приключений', 'menu': 'Главное меню'},
}
ROMAN = {0: 'I', 100: 'II', 200: 'III', 300: 'IV', 400: 'V'}
_CPK_CACHE = {}


def pack(opcode, payload):
    body = json.dumps(payload, separators=(',', ':'), ensure_ascii=False).encode('utf-8')
    return HEADER.pack(opcode, len(body)) + body


def read_exact(transport, size, stop=None, timeout=READ_SECONDS):
    deadline = time.monotonic() + timeout if timeout is not None else None
    data = bytearray()
    while len(data) < size:
        if stop is not None and stop.is_set():
            raise ConnectionAbortedError('Discord presence stopped')
        if deadline is not None and time.monotonic() >= deadline:
            raise TimeoutError('Discord response timed out')
        try:
            chunk = transport.read(size - len(data))
        except TimeoutError:
            continue
        if not chunk:
            raise ConnectionError('Discord closed the connection')
        data.extend(chunk)
    return bytes(data)


def read_frame(transport, stop=None, timeout=READ_SECONDS):
    while True:
        opcode, length = HEADER.unpack(read_exact(transport, HEADER.size, stop, timeout))
        if length > 1024 * 1024:
            raise ValueError('Discord frame is too large')
        body = read_exact(transport, length, stop) if length else b''
        if opcode == PING:
            transport.write(HEADER.pack(PONG, length) + body)
            continue
        if opcode == PONG:
            continue
        if opcode == CLOSE:
            raise ConnectionError('Discord closed the connection')
        if opcode != FRAME:
            raise ValueError('Unexpected Discord opcode')
        data = json.loads(body) if body else {}
        if not isinstance(data, dict):
            raise ValueError('Discord frame must contain an object')
        return opcode, data


def _decode_save(data):
    key, out = SAVE_KEY, bytearray()
    for b in data:
        out.append(b ^ (key & 0xFF))
        key = ((b << 56) | (key >> 8)) & 0xFFFFFFFFFFFFFFFF
    return bytes(out)


def _varint(data, i):
    value = shift = 0
    while True:
        b = data[i]
        i += 1
        value |= (b & 0x7F) << shift
        if b < 0x80:
            return value, i
        shift += 7


def _fields(data):
    out, i = [], 0
    while i < len(data):
        tag, i = _varint(data, i)
        num, wire = tag >> 3, tag & 7
        if wire == 0:
            val, i = _varint(data, i)
        elif wire == 1:
            val, i = data[i:i + 8], i + 8
        elif wire == 2:
            n, i = _varint(data, i)
            val, i = data[i:i + n], i + n
        elif wire == 5:
            val, i = data[i:i + 4], i + 4
        else:
            break
        out.append((num, wire, val))
    return out


def _read_settings():
    if os.environ.get('SANCTUARY_SETTINGS'):
        candidates = [Path(os.environ['SANCTUARY_SETTINGS'])]
    else:
        existing = [p for p in (Path('recompdata/settings.json'), Path('settings.json')) if p.is_file()]
        candidates = sorted(existing, key=lambda p: p.stat().st_mtime, reverse=True)
    for candidate in candidates:
        try:
            with open(candidate, 'r', encoding='utf-8') as f:
                data = json.load(f)
                if isinstance(data, dict):
                    return data
        except (OSError, ValueError):
            pass
    return {}


def _system_lang_pack():
    try:
        if WINDOWS:
            import ctypes
            lcid = ctypes.windll.kernel32.GetUserDefaultUILanguage()
            win_map = {
                0x0416: 'ptBR', 0x080A: 'esMX', 0x0C0A: 'esES', 0x040A: 'esES',
                0x040C: 'frFR', 0x0407: 'deDE', 0x0410: 'itIT', 0x0415: 'plPL',
                0x0419: 'ruRU', 0x0809: 'enGB', 0x0409: 'enUS',
            }
            if lcid in win_map:
                return win_map[lcid]
        import locale
        loc_name = (locale.getdefaultlocale()[0] or '').replace('-', '_')
        if loc_name:
            tag = loc_name[:2].lower() + loc_name[3:5].upper()
            if tag in LOCALE_TEXT:
                return tag
    except Exception:
        pass
    return 'enUS'


def _cpk_exists(lang, settings):
    for folder in (
        os.environ.get('SANCTUARY_PATCH_DIR') or settings.get('update_dir'),
        os.environ.get('SANCTUARY_GAME_DIR') or settings.get('game_dir'),
    ):
        if folder and (Path(folder) / 'CPKs' / f'{lang}_CoreCommon.cpk').is_file():
            return True
    return False


def _game_lang(settings, live=None):
    if isinstance(live, dict):
        live_lang = (live.get('lang') or '').strip()
        if live_lang in LOCALE_TEXT:
            return live_lang
    code = os.environ.get('SANCTUARY_LANGUAGE') or str(settings.get('language') or '')
    if code in LANG_PACKS:
        lang = LANG_PACKS[code]
        if _cpk_exists(lang, settings):
            return lang
    sys_lang = _system_lang_pack()
    if _cpk_exists(sys_lang, settings):
        return sys_lang
    return LANG_PACKS.get(code, sys_lang)


def _stl_hash(text):
    h = 0
    for b in text.encode('utf-8'):
        h = (h * 33 + b) & 0xFFFFFFFF
    return h


def _parse_stl(stl):
    out = {}
    off, sz = struct.unpack_from('<II', stl, 0x28)
    for i in range(0, sz, 24):
        _, _, voff, vlen, h, _ = struct.unpack_from('<6I', stl, 0x10 + off + i)
        if vlen:
            out[h] = stl[0x10 + voff:0x10 + voff + vlen].rstrip(b'\x00').decode('utf-8', 'ignore')
    return out


def _load_cpk_strings(lang, settings):
    if lang in _CPK_CACHE:
        return _CPK_CACHE[lang]
    data = {'classes': {}, 'difficulties': {}, 'areas': {}, 'greater_rift': 'Greater Rift'}
    try:
        import d3_cpk
        dirs = [os.environ.get('SANCTUARY_PATCH_DIR') or settings.get('update_dir'),
                os.environ.get('SANCTUARY_GAME_DIR') or settings.get('game_dir')]
        for folder in dirs:
            if not folder:
                continue
            cpk = Path(folder) / 'CPKs' / f'{lang}_CoreCommon.cpk'
            if not cpk.is_file():
                continue
            archive = d3_cpk.Archive(cpk)
            try:
                raw_cls = _parse_stl(archive.read('StringList\\Bnet_Classes.stl'))
                data['classes'] = {gbid: raw_cls[h] for gbid, (h, _) in CLASS_INFO.items() if h in raw_cls}
            except Exception:
                pass
            try:
                raw_gen = _parse_stl(archive.read('StringList\\General.stl'))
                data['difficulties'] = {
                    i: raw_gen[_stl_hash(f'Difficulty{i}')]
                    for i in range(20)
                    if _stl_hash(f'Difficulty{i}') in raw_gen
                }
            except Exception:
                pass
            try:
                data['areas'] = _parse_stl(archive.read('StringList\\LevelAreaNames.stl'))
            except Exception:
                pass
            try:
                raw_cq = _parse_stl(archive.read('StringList\\ConsoleQuest.stl'))
                gr_label = raw_cq.get(_stl_hash('GreaterRift'))
                if gr_label:
                    data['greater_rift'] = gr_label
            except Exception:
                pass
            break
    except Exception:
        pass
    _CPK_CACHE[lang] = data
    return data


def _read_live_state():
    user_dir = os.environ.get('SANCTUARY_USER_DIR')
    if user_dir:
        candidates = [Path(user_dir) / 'discord_state.json']
    else:
        existing = [
            p for p in (
                Path('recompdata') / 'user' / 'discord_state.json',
                Path('user') / 'discord_state.json',
            ) if p.is_file()
        ]
        candidates = sorted(existing, key=lambda p: p.stat().st_mtime, reverse=True)
    for path in candidates:
        if not path.is_file():
            continue
        try:
            data = json.loads(path.read_text(encoding='utf-8'))
            if isinstance(data, dict):
                return data
        except (OSError, ValueError):
            pass
    return None


def _savedata_roots():
    roots = []
    user_dir = os.environ.get('SANCTUARY_USER_DIR')
    if user_dir:
        roots.append(Path(user_dir) / 'savedata')
    roots.append(Path('recompdata') / 'user' / 'savedata')
    roots.append(Path('user') / 'savedata')
    return [r for r in roots if r.is_dir()]


def _latest_hero_and_paragon():
    hero_files = []
    for root in _savedata_roots():
        hero_files.extend(root.glob('*/*/autosave/heroes/*.dat'))
    if not hero_files:
        return None
    latest = max(hero_files, key=lambda p: p.stat().st_mtime)
    try:
        raw = _decode_save(latest.read_bytes())
        digest_bytes = next((v for n, w, v in _fields(raw) if n == 2 and w == 2), None)
        if not digest_bytes:
            return None
        hero = {'name': '', 'gbid_class': 0, 'level': 1, 'flags': 0, 'act': None}
        for num, wire, val in _fields(digest_bytes):
            if num == 3 and wire == 2:
                hero['name'] = val.decode('utf-8', 'ignore')
            elif num == 4 and wire == 5:
                hero['gbid_class'] = int.from_bytes(val, 'little')
            elif num == 5 and wire == 0:
                hero['level'] = val
            elif num == 6 and wire == 0:
                hero['flags'] = val
            elif num == 9 and wire == 0:
                hero['act'] = (val >> 1) ^ -(val & 1)
        # Paragon (alt_level) lives in account.dat partition 0..3
        paragon = 0
        acc_path = latest.parent.parent / 'account.dat'
        if acc_path.is_file():
            acc_raw = _decode_save(acc_path.read_bytes())
            hardcore = bool(hero['flags'] & 1)
            seasonal = bool(hero['flags'] & (1 << 27))
            target_part = (2 if seasonal else 0) + (1 if hardcore else 0)
            for num, wire, val in _fields(acc_raw):
                if num == 20 and wire == 2:
                    sub = {n: v for n, w, v in _fields(val) if w == 0}
                    if sub.get(1, 0) == target_part:
                        paragon = sub.get(8, 0)
                        break
        hero['paragon'] = paragon
        return hero
    except Exception:
        return None


def activity(started):
    settings = _read_settings()
    live = _read_live_state()
    lang = _game_lang(settings, live)
    loc = LOCALE_TEXT.get(lang, LOCALE_TEXT['enUS'])
    strings = _load_cpk_strings(lang, settings)
    class_names = strings['classes']
    hero = _latest_hero_and_paragon()

    live_cls = live.get('class_gbid') if isinstance(live, dict) and live.get('in_game') else None
    gbid_class = live_cls if isinstance(live_cls, int) and live_cls in CLASS_INFO else (hero['gbid_class'] if hero else 0)
    if gbid_class:
        cls = class_names.get(gbid_class) or CLASS_INFO.get(gbid_class, (0, 'Hero'))[1]
        live_lvl = live.get('level') if isinstance(live, dict) and live.get('in_game') else None
        level = live_lvl if isinstance(live_lvl, int) and 1 <= live_lvl <= 70 else (hero['level'] if hero else 1)
        live_para = live.get('paragon') if isinstance(live, dict) and live.get('in_game') else None
        paragon = live_para if isinstance(live_para, int) and live_para >= 0 else (hero['paragon'] if hero else 0)
        lvl_str = f"{cls} · {loc['lvl']} {level}"
        if paragon > 0:
            lvl_str += f" ({loc['para']} {paragon})"
    else:
        lvl_str = 'Diablo III: Reaper of Souls'

    if live is not None and live.get('in_game'):
        gr_tier = live.get('gr_tier')
        diff_idx = live.get('difficulty')
        if isinstance(gr_tier, int) and 1 <= gr_tier <= 150:
            diff_name = f"{strings['greater_rift']} {gr_tier}"
        else:
            diff_name = strings['difficulties'].get(diff_idx) if isinstance(diff_idx, int) else None
        details = f"{lvl_str} · {diff_name}" if diff_name else lvl_str
        if hero and (hero['flags'] & 1):
            details = f"{details} 💀"

        area_name = (live.get('area_name') or '').strip()
        areas = strings['areas']
        map_name = ''
        if area_name and areas:
            map_name = areas.get(_stl_hash(area_name)) or areas.get(_stl_hash(area_name.lower())) or ''
        if map_name:
            state = map_name
        elif hero and hero['act'] == 3000:
            state = loc['adv']
        elif hero and hero['act'] in ROMAN:
            state = f"{loc['act']} {ROMAN[hero['act']]}"
        else:
            state = 'SanctuaryPort'
    elif live is not None:
        details = 'Diablo III: Reaper of Souls'
        state = loc['menu']
    elif hero:
        details = f"{hero['name']} — {lvl_str}" if hero['name'] else lvl_str
        state_parts = []
        if hero['act'] == 3000:
            state_parts.append(loc['adv'])
        elif hero['act'] in ROMAN:
            state_parts.append(f"{loc['act']} {ROMAN[hero['act']]}")
        if hero['flags'] & 1:
            state_parts.append(loc['hc'])
        state = ' · '.join(state_parts) if state_parts else 'SanctuaryPort'
    else:
        details = 'Diablo III: Reaper of Souls'
        state = 'SanctuaryPort'

    payload = {
        'details': details[:128],
        'state': state[:128],
        'timestamps': {'start': int(started)},
    }
    image = os.environ.get('SANCTUARY_DISCORD_IMAGE', 'sanctuaryport').strip()
    if image:
        payload['assets'] = {
            'large_image': image,
            'large_text': 'Diablo III: Reaper of Souls',
        }
    return payload


def set_activity(pid, value=None):
    args = {'pid': pid}
    if value is not None:
        args['activity'] = value
    return pack(FRAME, {'cmd': 'SET_ACTIVITY', 'args': args, 'nonce': str(uuid.uuid4())})


class PipeTransport:
    def __init__(self, path):
        import ctypes
        import msvcrt

        self.handle = open(path, 'r+b', buffering=0)
        self.kernel32 = ctypes.WinDLL('kernel32', use_last_error=True)
        self.pipe = ctypes.c_void_p(msvcrt.get_osfhandle(self.handle.fileno()))
        # Nonblocking writes also prevent a stalled Discord client from holding up shutdown.
        mode = ctypes.c_uint32(1)  # PIPE_NOWAIT | PIPE_READMODE_BYTE
        if not self.kernel32.SetNamedPipeHandleState(self.pipe, ctypes.byref(mode), None, None):
            error = ctypes.WinError(ctypes.get_last_error())
            self.handle.close()
            raise error

    def write(self, data):
        if self.handle.write(data) != len(data):
            raise ConnectionError('Discord pipe could not accept the frame')

    def read(self, size):
        import ctypes

        deadline = time.monotonic() + POLL_SECONDS
        available = ctypes.c_uint32()
        while True:
            if not self.kernel32.PeekNamedPipe(self.pipe, None, 0, None, ctypes.byref(available), None):
                raise ctypes.WinError(ctypes.get_last_error())
            if available.value:
                return self.handle.read(min(size, available.value))
            if time.monotonic() >= deadline:
                raise TimeoutError
            time.sleep(0.01)

    def close(self):
        self.handle.close()


class SocketTransport:
    def __init__(self, path):
        self.sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.sock.settimeout(POLL_SECONDS)
        try:
            self.sock.connect(path)
        except OSError:
            self.sock.close()
            raise

    def write(self, data):
        self.sock.sendall(data)

    def read(self, size):
        return self.sock.recv(size)

    def close(self):
        self.sock.close()


def candidates():
    if WINDOWS:
        return [rf'\\?\pipe\discord-ipc-{index}' for index in range(10)]
    bases = [os.environ.get(name) for name in ('XDG_RUNTIME_DIR', 'TMPDIR', 'TMP', 'TEMP')] + ['/tmp']
    paths = []
    for base in dict.fromkeys(base for base in bases if base):
        for sub in ('', 'app/com.discordapp.Discord', 'snap.discord'):
            for index in range(10):
                paths.append(os.path.join(base, sub, f'discord-ipc-{index}'))
    return paths


def open_transport(stop=None):
    kind = PipeTransport if WINDOWS else SocketTransport
    for path in candidates():
        if stop is not None and stop.is_set():
            break
        try:
            return kind(path)
        except OSError:
            continue
    return None


def handshake(transport, client_id, stop=None):
    transport.write(pack(HANDSHAKE, {'v': 1, 'client_id': str(client_id)}))
    opcode, data = read_frame(transport, stop)
    if opcode != FRAME or data.get('evt') != 'READY':
        raise ConnectionError('Discord rejected the handshake')


def send_activity(transport, value, pid, stop=None):
    transport.write(set_activity(pid, value))
    _, data = read_frame(transport, stop)
    if data.get('evt') == 'ERROR':
        raise ConnectionError('Discord rejected the activity')


class Presence:
    def __init__(self, client_id=None, pid=None):
        self.transport = None
        self.thread = None
        self.stop = threading.Event()
        self.started = time.time()
        self.pid = os.getpid() if pid is None else pid
        self.client_id = client_id or os.environ.get('SANCTUARY_DISCORD_ID') or CLIENT_ID
        # Off unless the player turned it on (Advanced > Launcher, SANCTUARY_DISCORD=1).
        if not self.client_id or os.environ.get('SANCTUARY_DISCORD') != '1':
            return
        self.thread = threading.Thread(target=self.run, name='discord-presence', daemon=True)
        self.thread.start()

    def run(self):
        while not self.stop.is_set():
            self.connect()
            self.stop.wait(RETRY_SECONDS)

    def connect(self):
        transport = open_transport(self.stop)
        if transport is None:
            return
        self.transport = transport
        published = False
        try:
            handshake(transport, self.client_id, self.stop)
            last_payload = activity(self.started)
            send_activity(transport, last_payload, self.pid, self.stop)
            published = True
            while not self.stop.is_set():
                try:
                    _, data = read_frame(transport, self.stop, timeout=10)
                    if data.get('evt') == 'ERROR':
                        raise ConnectionError('Discord rejected the activity')
                except TimeoutError:
                    new_payload = activity(self.started)
                    if new_payload != last_payload:
                        send_activity(transport, new_payload, self.pid, self.stop)
                        last_payload = new_payload
        except (OSError, ValueError):
            pass
        finally:
            try:
                if published and self.stop.is_set():
                    transport.write(set_activity(self.pid))
                    transport.write(pack(CLOSE, {}))
            except OSError:
                pass
            finally:
                self.transport = None
                try:
                    transport.close()
                except OSError:
                    pass

    def close(self):
        self.stop.set()
        if self.thread:
            self.thread.join(JOIN_SECONDS)
