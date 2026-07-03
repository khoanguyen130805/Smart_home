"""
Nhận diện khuôn mặt mở cửa chính — chụp ~50 ảnh khi đăng ký.
Chạy cùng server.py hoặc: python face_door.py
"""
import json
import os
import threading
import time
import urllib.request
from datetime import datetime
from pathlib import Path

import cv2
import numpy as np

FACE_DIR = Path("face_data")
MODEL_FILE = FACE_DIR / "lbph_model.yml"
LABELS_FILE = FACE_DIR / "labels.json"
TARGET_SAMPLES = 50
MIN_CONFIDENCE = 55  # LBPH: càng thấp càng khớp

_lock = threading.Lock()
_recognizer = None
_labels = {}  # id -> name
_id_counter = 0
_watch_thread = None
_watch_stop = threading.Event()
_watch_status = {"running": False, "last_match": None, "last_open": None, "fps": 0}
_esp_ip = os.environ.get("ESP_IP", "192.168.1.100")


def _ensure_dirs():
    FACE_DIR.mkdir(exist_ok=True)


def _load_labels():
    global _labels, _id_counter
    if LABELS_FILE.exists():
        with open(LABELS_FILE, "r", encoding="utf-8") as f:
            _labels = {int(k): v for k, v in json.load(f).items()}
        _id_counter = max(_labels.keys(), default=-1) + 1
    else:
        _labels = {}
        _id_counter = 0


def _save_labels():
    with open(LABELS_FILE, "w", encoding="utf-8") as f:
        json.dump({str(k): v for k, v in _labels.items()}, f, ensure_ascii=False, indent=2)


def _get_recognizer():
    global _recognizer
    if _recognizer is None:
        _recognizer = cv2.face.LBPHFaceRecognizer_create(1, 8, 8, 8, 100.0)
    return _recognizer


def _detect_face(gray):
    cascade = cv2.CascadeClassifier(cv2.data.haarcascades + "haarcascade_frontalface_default.xml")
    faces = cascade.detectMultiScale(gray, scaleFactor=1.2, minNeighbors=5, minSize=(80, 80))
    if len(faces) == 0:
        return None
    x, y, w, h = max(faces, key=lambda f: f[2] * f[3])
    return gray[y : y + h, x : x + w]


def train_model():
    _ensure_dirs()
    _load_labels()
    images, ids = [], []
    for label_id, name in _labels.items():
        user_dir = FACE_DIR / name
        if not user_dir.exists():
            continue
        for img_path in user_dir.glob("*.jpg"):
            img = cv2.imread(str(img_path), cv2.IMREAD_GRAYSCALE)
            if img is not None:
                images.append(img)
                ids.append(label_id)
    if not images:
        return False, "Chưa có ảnh đăng ký"
    rec = _get_recognizer()
    rec.train(images, np.array(ids))
    rec.write(str(MODEL_FILE))
    return True, f"Đã huấn luyện {len(images)} ảnh · {len(_labels)} người"


def register_capture(name: str, count: int = 1):
    """Chụp count ảnh từ webcam, trả về (ok, path hoặc msg, total)."""
    _ensure_dirs()
    _load_labels()
    name = name.strip()
    if not name:
        return False, "Thiếu tên", 0
    user_dir = FACE_DIR / name
    user_dir.mkdir(exist_ok=True)
    existing = len(list(user_dir.glob("*.jpg")))
    if name not in _labels.values():
        global _id_counter
        _labels[_id_counter] = name
        _id_counter += 1
        _save_labels()
    cap = cv2.VideoCapture(0, cv2.CAP_DSHOW)
    if not cap.isOpened():
        return False, "Không mở được webcam", existing
    saved = 0
    for _ in range(count * 3):
        ret, frame = cap.read()
        if not ret:
            continue
        gray = cv2.cvtColor(frame, cv2.COLOR_BGR2GRAY)
        face = _detect_face(gray)
        if face is None:
            time.sleep(0.05)
            continue
        face = cv2.resize(face, (200, 200))
        idx = existing + saved
        path = user_dir / f"{idx:03d}.jpg"
        cv2.imwrite(str(path), face)
        saved += 1
        if saved >= count:
            break
        time.sleep(0.12)
    cap.release()
    total = existing + saved
    if saved == 0:
        return False, "Không phát hiện khuôn mặt — nhìn thẳng camera", total
    return True, f"Đã chụp {saved} ảnh", total


def register_user(name: str, target: int = TARGET_SAMPLES):
    """Đăng ký đủ target ảnh (mặc định 50)."""
    total = 0
    while total < target:
        batch = min(10, target - total)
        ok, msg, total = register_capture(name, batch)
        if not ok and total == 0:
            return False, msg, 0
        if total >= target:
            break
    ok, train_msg = train_model()
    return ok, f"Đăng ký {name}: {total}/{target} ảnh. {train_msg}", total


def list_users():
    _load_labels()
    result = []
    for lid, name in _labels.items():
        user_dir = FACE_DIR / name
        n = len(list(user_dir.glob("*.jpg"))) if user_dir.exists() else 0
        result.append({"id": lid, "name": name, "samples": n, "ready": n >= TARGET_SAMPLES})
    return result


def open_main_door(esp_ip: str = None):
    ip = esp_ip or _esp_ip
    try:
        url = f"http://{ip}/mo_cua_chinh"
        urllib.request.urlopen(url, timeout=3)
        _watch_status["last_open"] = datetime.now().isoformat()
        return True
    except Exception as e:
        print(f"[FaceDoor] Mở cửa lỗi: {e}")
        return False


def _watch_loop(esp_ip: str, cooldown_sec: float = 8.0):
    global _watch_status
    if not MODEL_FILE.exists():
        _watch_status["running"] = False
        return
    rec = _get_recognizer()
    rec.read(str(MODEL_FILE))
    _load_labels()
    inv_labels = {v: k for k, v in _labels.items()}
    cap = cv2.VideoCapture(0, cv2.CAP_DSHOW)
    last_open = 0.0
    _watch_status["running"] = True
    while not _watch_stop.is_set():
        t0 = time.time()
        ret, frame = cap.read()
        if not ret:
            time.sleep(0.1)
            continue
        gray = cv2.cvtColor(frame, cv2.COLOR_BGR2GRAY)
        face = _detect_face(gray)
        if face is not None:
            face = cv2.resize(face, (200, 200))
            label_id, conf = rec.predict(face)
            name = _labels.get(label_id, "?")
            _watch_status["last_match"] = {"name": name, "confidence": float(conf), "at": datetime.now().isoformat()}
            if conf < MIN_CONFIDENCE and (time.time() - last_open) > cooldown_sec:
                print(f"[FaceDoor] Nhận diện {name} (conf={conf:.1f}) → mở cửa chính")
                if open_main_door(esp_ip):
                    last_open = time.time()
        _watch_status["fps"] = round(1.0 / max(time.time() - t0, 0.001), 1)
        time.sleep(0.05)
    cap.release()
    _watch_status["running"] = False


def start_watch(esp_ip: str = None):
    global _watch_thread
    if _watch_status["running"]:
        return False, "Đang chạy rồi"
    if not MODEL_FILE.exists():
        return False, "Chưa có model — đăng ký khuôn mặt trước"
    _watch_stop.clear()
    ip = esp_ip or _esp_ip
    _watch_thread = threading.Thread(target=_watch_loop, args=(ip,), daemon=True)
    _watch_thread.start()
    return True, "Đã bật nhận diện · mở cửa chính khi khớp"


def stop_watch():
    _watch_stop.set()
    return True, "Đã dừng nhận diện"


def get_status():
    _load_labels()
    return {
        "users": list_users(),
        "watch": dict(_watch_status),
        "model_ready": MODEL_FILE.exists(),
        "target_samples": TARGET_SAMPLES,
    }


_ensure_dirs()
_load_labels()
