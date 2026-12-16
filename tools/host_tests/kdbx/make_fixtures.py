# Makes the KeePass test files with pykeepass (python -m pip install pykeepass).
# Usage: python make_fixtures.py <out dir>. Master password: "correct horse 9!".
import os, sys
from pykeepass import create_database, PyKeePass
from construct import Container

out = sys.argv[1]
PW = "correct horse 9!"

def fill(kp):
    g = kp.add_group(kp.root_group, "Email")
    kp.add_entry(kp.root_group, "Bank & <Co>", "tom", "p@ss \"wörd\" ✓", url="https://bank.example")
    e = kp.add_entry(g, "Mail", "tom@example.com", "first")
    e.save_history()
    e.password = "second"
    kp.add_entry(g, "No password", "nobody", "")
    t = kp.add_entry(kp.root_group, "GitHub", "tomt", "gh-secret")
    t.otp = "otpauth://totp/GitHub:tomt?secret=JBSWY3DPEHPK3PXP&issuer=GitHub&period=30&digits=6"
    t2 = kp.add_entry(kp.root_group, "Legacy 2FA", "x", "y")
    t2.set_custom_property("TOTP Seed", "GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ", protect=True)
    t2.set_custom_property("TOTP Settings", "30;8")
    d = kp.add_entry(kp.root_group, "Deleted one", "gone", "gone")
    kp.trash_entry(d)

def make(name, cipher="aes256", kdf="argon2d", mem=1024*1024, it=2, rounds=1000):
    path = os.path.join(out, name)
    kp = create_database(path, password=PW)
    h = kp.kdbx.header.value.dynamic_header
    h.cipher_id.data = cipher
    dct = h.kdf_parameters.data.dict
    if kdf == "argon2id":
        dct["$UUID"].value = bytes.fromhex("9e298b1956db4773b23dfc3ec6f0a1e6")
    if kdf.startswith("argon2"):
        dct.M.value = mem
        dct.I.value = it
        dct.P.value = 1
    else:
        # AES-KDF: $UUID, R (rounds), S (seed)
        dct["$UUID"].value = bytes.fromhex("c9d9f39a628a4460bf740d08c18a4fea")
        del dct["I"], dct["M"], dct["P"], dct["V"]
        dct["R"] = Container(type=5, key="R", value=rounds, next_byte=66)
        s = dct.pop("S")
        s.next_byte = 0
        dct["S"] = s
        dct["$UUID"].next_byte = 5
    if cipher == "chacha20":
        h.encryption_iv.data = os.urandom(12)
    fill(kp)
    kp.save()
    kp2 = PyKeePass(path, password=PW)
    print(name, len(kp2.entries), os.path.getsize(path))

make("argon2d_aes.kdbx")
make("argon2id_chacha.kdbx", cipher="chacha20", kdf="argon2id")
make("aeskdf_aes.kdbx", kdf="aes", rounds=1000)
make("argon2_64mb.kdbx", mem=64*1024*1024, it=1)
make("argon2id_6mb.kdbx", kdf="argon2id", mem=6*1024*1024, it=1)
