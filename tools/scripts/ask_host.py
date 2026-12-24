"""What a host answers to the launcher: python ask_host.py [address] [port]."""
import socket, struct, sys
args = [a for a in sys.argv[1:] if not a.startswith("--")]
where = (args[0] if args else "127.0.0.1", int(args[1]) if len(args) > 1 else 27015)
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.settimeout(1)
INFO = "<IIHBBB32s48s3IB"
s.sendto(struct.pack("<4sI", b"MCQQ", 7).ljust(struct.calcsize(INFO), b"\0"), where)
try:
    magic, token, version, mode, players, most, place, nick, car, flags, district, locked = struct.unpack(INFO, s.recv(512))
    text = lambda b: b.split(b"\0")[0].decode("utf-8", "replace")
    print(f"version {version}, mode {mode}, {players} of {most}, place \"{text(place)}\", nick \"{text(nick)}\", car {car}, flags {flags:X}, district {district}{', asks for a password' if locked else ''}")
except (socket.timeout, ConnectionResetError) as error:
    print("no answer:", type(error).__name__)
