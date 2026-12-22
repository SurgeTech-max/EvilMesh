# (1.45) Packet signing as Meshtastic 2.8 (pre-release) signs. Run from session141.py (exec'd: it shares its helpers).
# Works with the pinned 2.7.26 classes (they do not know the signing fields: a signed packet must still read as before)
# and with 2.8's classes (the fields read by name). Signatures are checked with Python's cryptography (Ed25519), the
# bytes they cover built here from the 2.8 sources' description, not from the C++ code.
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey, Ed25519PublicKey
from cryptography.exceptions import InvalidSignature
HAS28 = 'packet_signature_policy' in config_pb2.Config.SecurityConfig.DESCRIPTOR.fields_by_name
print('signing steps with', '2.8 classes' if HAS28 else 'classes without the signing fields (2.7)')
P25519 = 2**255 - 19
def ed_from_x(u):                                       # Montgomery u -> Edwards y, sign bit 0 (XEdDSA)
    u = int.from_bytes(u, 'little')
    return ((u - 1) * pow(u + 1, P25519 - 2, P25519) % P25519).to_bytes(32, 'little')
def x_from_ed(y):
    y = int.from_bytes(y, 'little') & ((1 << 255) - 1)
    return ((1 + y) * pow(1 - y, P25519 - 2, P25519) % P25519).to_bytes(32, 'little')
def signed_bytes(frm, pid, to, d):                      # 2.8's buildSigningBuffer, as its sources describe it
    flags = (1 if d.want_response else 0) | (2 if d.HasField('bitfield') else 0)
    return (bytes([1]) + struct.pack('<IIIIIIII', frm, pid, to, d.portnum, d.request_id, d.reply_id, d.emoji,
                                      d.bitfield if d.HasField('bitfield') else 0) + bytes([flags]) + d.payload)
def raw_data(b):                                        # the decrypted Data of a frame on the public channel
    frm, pid = struct.unpack('<II', b[4:12])
    return ctr(frm, pid, b[16:])
def sig_of(raw):                                        # field 10 (64 bytes) written last
    return raw[-64:] if len(raw) >= 66 and raw[-66:-64] == b'\x52\x40' else None
SN = 0x33445566
while True:                                             # a node of 2.8: an Ed25519 key whose public key has sign bit 0
    sk = Ed25519PrivateKey.generate()
    edpub = sk.public_key().public_bytes(serialization.Encoding.Raw, serialization.PublicFormat.Raw)
    if not edpub[31] & 0x80: break
SPUB = x_from_ed(edpub)
check(ed_from_x(SPUB) == edpub, 'the Curve25519 key of the 2.8 node maps back to its Ed25519 key')
def signed_air(to, frm, pid, d, sig=None, change=None):
    sig = sig or sk.sign(signed_bytes(frm, pid, to, d))
    raw = d.SerializeToString() + b'\x52\x40' + sig
    if change: raw = change(raw)
    return struct.pack('<IIIBBBB', to, frm, pid, 3 | (3 << 5), HASH, 0, 0x44) + ctr(frm, pid, raw), sig

step('I 1', res('I 1 1', 'signing on (on the Cardputer), the key pair made'))
get(0xF90, 'get_config security: Balanced, the key pair kept', lambda a: a.get_config_response.security.private_key == NEWPRIV and
    (not HAS28 or a.get_config_response.security.packet_signature_policy == 1), get_config_request=admin_pb2.AdminMessage.SECURITY_CONFIG)
get(0xF91, 'get_device_metadata: has_xeddsa', lambda a: not HAS28 or a.get_device_metadata_response.has_xeddsa, get_device_metadata_request=True)
set_ok(0xF92, 'security page saved by an app that does not know signing (policy left out): taken, signing stays on', kind='R 9',
       set_config=Cfg(security=Cfg.SecurityConfig(public_key=newpub, private_key=NEWPRIV)))
if HAS28:
    set_ok(0xF93, 'security page saved unchanged (Balanced)', kind='R 9', set_config=Cfg(security=Cfg.SecurityConfig(private_key=NEWPRIV,
           packet_signature_policy=1)))
    refused(0xF94, 'security: Strict from the app (set on the Cardputer)', set_config=Cfg(security=Cfg.SecurityConfig(packet_signature_policy=2)))
get(0xF95, 'still on after the app', lambda a: not HAS28 or a.get_config_response.security.packet_signature_policy == 1,
    get_config_request=admin_pb2.AdminMessage.SECURITY_CONFIG)
# a text to everyone, signed: read by the classes as the text (2.7's skip field 10), the signature good for Ed25519
step('S signed for everyone')
def own_signed(g):
    o = [g2 for g2 in g if g2.startswith('O ')]
    ok = False
    for g2 in o:
        b = bytes.fromhex(g2[2:])
        if b[13] == 0: continue
        h, d = unair(b)
        if h['frm'] != ME or d.payload != b'signed for everyone': continue
        raw = raw_data(b)
        sig = sig_of(raw)
        good = False
        if sig is not None:
            try:
                Ed25519PublicKey.from_public_bytes(ed_from_x(newpub)).verify(sig, signed_bytes(h['frm'], h['id'], h['to'], d)); good = True
            except InvalidSignature: pass
        ok = good and d.portnum == portnums_pb2.TEXT_MESSAGE_APP and (not HAS28 or d.xeddsa_signature == sig)
        print('signed text: %d bytes of Data, signature %s' % (len(raw), 'good' if good else 'BAD'))
    check(ok, 'own text to everyone: signed, the signature verified by Ed25519 (cryptography), the text unchanged for the classes')
step('O', own_signed)
def app_sig(want_signed):                               # the app's own (junk) signature never goes on the air
    def f(g):
        t = [bytes.fromhex(x[2:]) for x in g if x.startswith('O ')]
        t = [b for b in t if b[13] != 0 and unair(b)[0]['frm'] == ME and unair(b)[1].payload == b'from the app']
        sig = sig_of(raw_data(t[0])) if len(t) == 1 else b''
        good = False
        if sig:
            h, d = unair(t[0])
            try:
                Ed25519PublicKey.from_public_bytes(ed_from_x(newpub)).verify(sig, signed_bytes(h['frm'], h['id'], h['to'], d)); good = True
            except InvalidSignature: pass
        check(len(t) == 1 and (good if want_signed else sig is None),
              'a signature set by the app: %s' % ('replaced by a good one' if want_signed else 'left off (signing off)'))
    return f
if HAS28:
    step(T(mesh_pb2.ToRadio(packet=mesh_pb2.MeshPacket(to=BC, id=0x5101, decoded=mesh_pb2.Data(portnum=portnums_pb2.TEXT_MESSAGE_APP,
         payload=b'from the app', xeddsa_signature=b'\x11' * 64)))), res('R 2', 'the app sends a text with a signature of its own'))
    step('O', app_sig(True))
# a 2.8 node: its card (unsigned: 2.8 signs a node's card only when its number comes from its key), then signed packets
step('A ' + air(BC, SN, 0x5000, mesh_pb2.Data(portnum=portnums_pb2.NODEINFO_APP, payload=mesh_pb2.User(id='!33445566', long_name='Signal Peak',
            short_name='SP', hw_model=43, public_key=SPUB).SerializeToString())).hex(), res('X 4', 'the 2.8 node\'s card (its key kept)'))
step('D')
TXT = mesh_pb2.Data(portnum=portnums_pb2.TEXT_MESSAGE_APP, payload=b'signed by Signal Peak', bitfield=1)
f1, s1 = signed_air(BC, SN, 0x5001, TXT)
step('A ' + f1.hex(), res('X 3', 'a text signed by the 2.8 node (Ed25519 of cryptography): taken'))
def signed_in(g):
    p = [x.packet for x in fr(g) if x.WhichOneof('payload_variant') == 'packet' and x.packet.id == 0x5001]
    check(len(p) == 1 and p[0].decoded.payload == b'signed by Signal Peak' and (not HAS28 or p[0].xeddsa_signed),
          'to the app as signed (xeddsa_signed): %s' % (p[0] if p else 'nothing'))
step('D', signed_in)
f2, _ = signed_air(BC, SN, 0x5002, TXT, sig=s1)         # the same signature under another id
step('A ' + f2.hex(), res('X 10', 'a signature moved to another packet: dropped (MTR_REFUSED)'))
f3, _ = signed_air(BC, SN, 0x5003, TXT, change=lambda r: r.replace(b'Signal', b'Sign@l'))
step('A ' + f3.hex(), res('X 10', 'a signed text changed on the way: dropped'))
f4, _ = signed_air(BC, SN, 0x5004, TXT, change=lambda r: r[:-66] + b'\x52\x3f' + r[-64:-1])
step('A ' + f4.hex(), res('X 10', 'a signature of 63 bytes: dropped'))
step('A ' + f1.hex(), res('X 1', 'the good one again: a copy (MTR_DUP)'))
def none_dropped(g):
    p = [x.packet.id for x in fr(g) if x.WhichOneof('payload_variant') == 'packet' and x.packet.id in (0x5002, 0x5003, 0x5004)]
    check(p == [], 'nothing dropped reaches the app: %s' % p)
step('D', none_dropped)
# an unsigned card renaming a node seen signing: kept (2.8's Balanced)
step('A ' + air(BC, SN, 0x5005, mesh_pb2.Data(portnum=portnums_pb2.NODEINFO_APP, payload=mesh_pb2.User(id='!33445566', long_name='Impostor',
            short_name='IM', hw_model=43, public_key=SPUB).SerializeToString())).hex())
def kept_name(g):
    ns = {x.node_info.num: x.node_info for x in fr(g) if x.WhichOneof('payload_variant') == 'node_info'}
    n = ns.get(SN)
    check(n is not None and n.user.long_name == 'Signal Peak' and (not HAS28 or n.has_xeddsa_signed), 'the name kept, the node listed as signing: %s' % n)
    me = ns.get(ME)
    check(me is not None and (not HAS28 or me.has_xeddsa_signed), 'this device listed as signing')
step(T(mesh_pb2.ToRadio(want_config_id=5353))); step('D', kept_name)
step('I 0', res('I 0 0', 'signing off'))
get(0xF96, 'get_config security: Compatible', lambda a: not HAS28 or a.get_config_response.security.packet_signature_policy == 0,
    get_config_request=admin_pb2.AdminMessage.SECURITY_CONFIG)
if HAS28:
    refused(0xF97, 'security: Balanced from the app while off', set_config=Cfg(security=Cfg.SecurityConfig(packet_signature_policy=1)))
f5, _ = signed_air(BC, SN, 0x5006, TXT, sig=s1)
step('A ' + f5.hex(), res('X 3', 'off: a signature is not looked at (as 1.44)'))
if HAS28:
    step(T(mesh_pb2.ToRadio(packet=mesh_pb2.MeshPacket(to=BC, id=0x5102, decoded=mesh_pb2.Data(portnum=portnums_pb2.TEXT_MESSAGE_APP,
         payload=b'from the app', xeddsa_signature=b'\x11' * 64)))), res('R 2', 'off: the app sends a text with a signature of its own'))
    step('O', app_sig(False))
step('S plain again')
def own_plain(g):
    o = [bytes.fromhex(x[2:]) for x in g if x.startswith('O ')]
    t = [b for b in o if b[13] != 0 and unair(b)[0]['frm'] == ME and unair(b)[1].payload == b'plain again']
    check(len(t) == 1 and sig_of(raw_data(t[0])) is None, 'off: own text not signed')
step('O', own_plain)
exec(open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'session1451.py')).read())   # (1.45.1) protocol level
