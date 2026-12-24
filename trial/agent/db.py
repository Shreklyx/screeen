"""Which of an app's code hashes the login items' database (a keyed archive) keeps.
db.py <copy of the database> <hashes: name and hash in each line> <the app's name in the database> [all: its fields]"""
import plistlib
import sys

raw = open(sys.argv[1], "rb").read()
known = [line.split() for line in open(sys.argv[2]) if len(line.split()) == 2]
name = sys.argv[3]
if not raw:
    sys.exit("(the database could not be read)")


def which(data):
    return [n for n, h in known if bytes.fromhex(h) in data]


def plain(value, objects, depth=0):
    """The value a UID stands for, containers up to a few levels."""
    if isinstance(value, plistlib.UID):
        value = objects[value.data]
    if depth > 4:
        return value
    if isinstance(value, dict) and "NS.keys" in value:
        return {str(plain(k, objects, depth + 1)): plain(v, objects, depth + 1) for k, v in zip(value["NS.keys"], value["NS.objects"])}
    if isinstance(value, dict) and "NS.data" in value:
        return value["NS.data"]
    if isinstance(value, dict) and "NS.relative" in value:
        return plain(value["NS.relative"], objects, depth + 1)
    if isinstance(value, dict) and "NS.objects" in value:
        return [plain(v, objects, depth + 1) for v in value["NS.objects"]]
    return value


archive = plistlib.loads(raw)
objects = archive.get("$objects", [])
items = []
for o in objects:
    if not isinstance(o, dict) or "$class" not in o:
        continue
    fields = {k: plain(v, objects) for k, v in o.items() if k != "$class"}
    if any(isinstance(v, str) and name in v for v in fields.values()):
        items.append((objects[o["$class"].data].get("$classname", "?"), fields))
if len(sys.argv) > 4:
    print(len(raw), "bytes,", len(objects), "objects")
    for kind, fields in items:
        print("--", kind)
        for k, v in sorted(fields.items()):
            if isinstance(v, bytes):
                print("   ", k, "=", len(v), "bytes", v.hex()[:360], "holds", which(v))
            else:
                print("   ", k, "=", str(v)[:200], ("holds " + str(which(repr(v).encode()))) if isinstance(v, dict) else "")
in_items = []
for kind, fields in items:
    for k, v in fields.items():
        for n in which(v) if isinstance(v, bytes) else []:
            in_items.append("%s (%s, %s)" % (n, k, str(fields.get("identifier") or fields.get("name"))[-14:]))
print("; ".join(in_items) or ("somewhere: " + ", ".join(which(raw)) if which(raw) else "none of its hashes") + ", items: %d" % len(items))
