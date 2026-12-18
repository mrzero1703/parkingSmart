import argparse
import json
import logging
import re
import sqlite3
import ssl
from contextlib import closing
from pathlib import Path

from parking_db import open_database, query_history, record_event


FOLDER = Path(__file__).resolve().parent
EVENT_TOPIC = "parking/event"
QUERY_TOPIC = "parking/history/query"
RESULT_TOPIC = "parking/history/result"
LOG = logging.getLogger("parking.database")


def run_collector(db, settings):
    import paho.mqtt.client as mqtt

    username = settings["username"]
    password = settings["password"]
    if not username or not password:
        raise ValueError("Điền tài khoản MQTT của tiến trình lưu dữ liệu trong database/config.json.")

    client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, protocol=mqtt.MQTTv311)
    client.username_pw_set(username, password)
    client.tls_set_context(ssl.create_default_context())
    client.reconnect_delay_set(2, 30)

    def on_connect(connection, userdata, flags, reason, properties):
        if reason.is_failure:
            LOG.error("EMQX từ chối kết nối (%s)", reason)
            return
        LOG.info("Đã kết nối EMQX. Đang đăng ký nhận sự kiện và truy vấn.")
        connection.subscribe([(EVENT_TOPIC, 1), (QUERY_TOPIC, 0)])

    def on_subscribe(connection, userdata, mid, reasons, properties):
        if any(reason.is_failure for reason in reasons):
            LOG.error("Broker từ chối đăng ký MQTT. Kiểm tra quyền của tiến trình lưu dữ liệu.")
        else:
            LOG.info("Đã đăng ký MQTT. Đang lưu dữ liệu vào SQLite.")

    def on_message(connection, userdata, message):
        if message.retain or len(message.payload) > 4096:
            return
        request_id = None
        try:
            payload = json.loads(message.payload)
            if not isinstance(payload, dict):
                return
            if message.topic == EVENT_TOPIC:
                record_event(db, payload)
                return
            if message.topic != QUERY_TOPIC:
                return
            identifier = payload.get("id")
            if not isinstance(identifier, str) or not re.fullmatch(r"[0-9a-f]{32}", identifier):
                return
            request_id = identifier
            response = query_history(db, payload["day"], payload.get("uid", ""), payload.get("offset", 0), payload.get("limit", 25))
        except (ValueError, TypeError, AttributeError, KeyError, OverflowError):
            LOG.warning("Bỏ qua dữ liệu MQTT không hợp lệ trên %s", message.topic)
            response = {"error": "Truy vấn lịch sử không hợp lệ."}
        except sqlite3.Error:
            LOG.exception("Không xử lý được dữ liệu SQLite.")
            response = {"error": "Không truy vấn được database."}

        if request_id:
            connection.publish(RESULT_TOPIC, json.dumps({"id": request_id, **response}), qos=1, retain=False)

    client.on_connect = on_connect
    client.on_subscribe = on_subscribe
    client.on_message = on_message
    client.connect_async(settings["host"], settings.get("port", 8883), keepalive=30)
    try:
        client.loop_forever(retry_first_connection=True)
    finally:
        client.disconnect()


def main():
    parser = argparse.ArgumentParser(description="Lưu và truy vấn lịch sử bãi xe bằng SQLite.")
    parser.add_argument("--db", type=Path, default=FOLDER / "parking.sqlite3")
    parser.add_argument("--config", type=Path, default=FOLDER / "config.json")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--init", action="store_true", help="Tạo database và bảng lịch sử.")
    mode.add_argument("--date", help="Đọc lịch sử của một ngày YYYY-MM-DD từ SQLite.")
    parser.add_argument("--uid", default="", help="Lọc theo phần đầu của mã thẻ.")
    parser.add_argument("--offset", type=int, default=0)
    args = parser.parse_args()

    logging.basicConfig(level=logging.INFO, format="%(asctime)s %(levelname)s %(message)s")
    try:
        with closing(open_database(args.db)) as db:
            if args.init:
                LOG.info("Đã khởi tạo SQLite tại %s", args.db)
            elif args.date:
                print(json.dumps(query_history(db, args.date, args.uid, args.offset), ensure_ascii=False, indent=2))
            else:
                settings = json.loads(args.config.read_text(encoding="utf-8-sig"))
                run_collector(db, settings)
    except KeyboardInterrupt:
        LOG.info("Đã dừng tiến trình lưu dữ liệu.")
    except (ImportError, OSError, ValueError, KeyError, TypeError, sqlite3.Error) as error:
        LOG.error("%s", error)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
