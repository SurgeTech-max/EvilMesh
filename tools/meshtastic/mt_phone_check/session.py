# End-to-end check of NightGlass's Meshtastic phone link and air packets, judged by Google's protobuf classes compiled
# from the official Meshtastic .proto files and by the Python cryptography library (both independent of the C++ code).
#
#   ./run.sh <folder with the compiled classes>       (a folder holding meshtastic/mesh_pb2.py and the others)
#
# The classes are not in this repository (the .proto files are Meshtastic's, GPL-3): make them with
#   git clone https://github.com/meshtastic/protobufs && pip install grpcio-tools protobuf cryptography
#   python -m grpc_tools.protoc -I protobufs --python_out=<folder> protobufs/meshtastic/*.proto
import sys, struct, subprocess, os
sys.path.insert(0, sys.argv[1] if len(sys.argv) > 1 else os.environ.get('MT_PB', 'pyproto'))
HARNESS = sys.argv[2] if len(sys.argv) > 2 else './harness'
from meshtastic import mesh_pb2, portnums_pb2, config_pb2, channel_pb2, admin_pb2
from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes
KEY = bytes.fromhex('d4f1bb3a20290759f0bcffabcf4e6901'); HASH = 0x08
ME, X = 0xa1b2c3d4, 0x11223344
BC = 0xffffffff
fails = 0
def check(cond, what):
    global fails
    if not cond: fails += 1; print('FAIL', what)
def ctr(frm, pid, b):
    nonce = struct.pack('<I', pid) + b'\0'*4 + struct.pack('<I', frm) + b'\0'*4
    e = Cipher(algorithms.AES(KEY), modes.CTR(nonce)).encryptor(); return e.update(b) + e.finalize()
def air(to, frm, pid, data, hop=3, start=3, ack=False, relay=0x44):
    flags = hop | (8 if ack else 0) | (start << 5)
    return struct.pack('<IIIBBBB', to, frm, pid, flags, HASH, 0, relay) + ctr(frm, pid, data.SerializeToString())
def unair(b):
    to, frm, pid, flags, h, nh, relay = struct.unpack('<IIIBBBB', b[:16])
    d = mesh_pb2.Data.FromString(ctr(frm, pid, b[16:]))
    return dict(to=to, frm=frm, id=pid, hop=flags & 7, ack=bool(flags & 8), start=flags >> 5, hash=h, relay=relay), d
def T(msg): return 'T ' + msg.SerializeToString().hex()
script = []
script += [T(mesh_pb2.ToRadio(want_config_id=4242)), 'D']                                                    # 1
script += ['A ' + air(BC, X, 0x1001, mesh_pb2.Data(portnum=portnums_pb2.TEXT_MESSAGE_APP, payload='héllo 👋'.encode())).hex(), 'D']   # 2
u = mesh_pb2.User(id='!11223344', long_name='Base Camp', short_name='BC', hw_model=43)
script += ['A ' + air(BC, X, 0x1002, mesh_pb2.Data(portnum=portnums_pb2.NODEINFO_APP, payload=u.SerializeToString(), want_response=True)).hex(), 'O']  # 3
pk = mesh_pb2.MeshPacket(to=BC, id=0x55, want_ack=True, decoded=mesh_pb2.Data(portnum=portnums_pb2.TEXT_MESSAGE_APP, payload=b'hi from app'))
script += [T(mesh_pb2.ToRadio(packet=pk)), 'D', 'N 3000', 'O']                                                 # 4,5
script += ['ECHO55', 'D']                                                                                     # 6
pk2 = mesh_pb2.MeshPacket(to=X, id=0x66, want_ack=True, decoded=mesh_pb2.Data(portnum=portnums_pb2.TEXT_MESSAGE_APP, payload=b'direct'))
script += [T(mesh_pb2.ToRadio(packet=pk2)), 'D', 'N 3000', 'O']                                               # 7
rt = mesh_pb2.Routing(error_reason=mesh_pb2.Routing.NONE)
script += ['A ' + air(ME, X, 0x1003, mesh_pb2.Data(portnum=portnums_pb2.ROUTING_APP, payload=rt.SerializeToString(), request_id=0x66)).hex(), 'D']
script += ['A ' + air(ME, X, 0x77, mesh_pb2.Data(portnum=portnums_pb2.TEXT_MESSAGE_APP, payload=b'dm to you'), ack=True).hex(), 'D', 'N 3000', 'O']  # 8
script += [T(mesh_pb2.ToRadio(want_config_id=69421)), 'D']                                                    # 9
script += [T(mesh_pb2.ToRadio(want_config_id=69420)), 'D']                                                    # 10
pk3 = mesh_pb2.MeshPacket(to=BC, id=0x99, channel=1, decoded=mesh_pb2.Data(portnum=portnums_pb2.TEXT_MESSAGE_APP, payload=b'x'))
script += [T(mesh_pb2.ToRadio(packet=pk3)), 'D']                                                              # 11
pk4 = mesh_pb2.MeshPacket(to=BC, id=0x88, want_ack=True, decoded=mesh_pb2.Data(portnum=portnums_pb2.TEXT_MESSAGE_APP, payload=b'nobody'))
script += [T(mesh_pb2.ToRadio(packet=pk4)), 'D', 'N 3000', 'O', 'N 21000', 'O', 'N 21000', 'O', 'N 21000', 'O', 'D']   # 13
ppos = mesh_pb2.Position(latitude_i=401234567, longitude_i=-1051234567, altitude=1600, precision_bits=32)
pk5 = mesh_pb2.MeshPacket(to=BC, id=0xA1, decoded=mesh_pb2.Data(portnum=portnums_pb2.POSITION_APP, payload=ppos.SerializeToString()))
script += [T(mesh_pb2.ToRadio(packet=pk5)), 'D', 'N 30000', 'O']                                               # 14: the phone's location, sharing off
pk6 = mesh_pb2.MeshPacket(to=BC, id=0xA2, decoded=mesh_pb2.Data(portnum=portnums_pb2.POSITION_APP, payload=ppos.SerializeToString()))
script += ['P 1', T(mesh_pb2.ToRadio(packet=pk6)), 'D', 'N 3000', 'O']                                         # 15: sharing on
script += [T(mesh_pb2.ToRadio(heartbeat=mesh_pb2.Heartbeat())), 'D']
script += [T(mesh_pb2.ToRadio(disconnect=True)), 'D']
# (1.37) a second channel, NCMesh, with the public key: the app is told of it, sends on it, hears from it
NCH = 0x3c
def airc(to, frm, pid, data, h):
    return struct.pack('<IIIBBBB', to, frm, pid, 3 | (3 << 5), h, 0, 0x44) + ctr(frm, pid, data.SerializeToString())
pk5 = mesh_pb2.MeshPacket(to=BC, id=0xC1, channel=1, decoded=mesh_pb2.Data(portnum=portnums_pb2.TEXT_MESSAGE_APP, payload=b'on ncmesh'))
script += ['C NCMesh', T(mesh_pb2.ToRadio(want_config_id=4343)), 'D', T(mesh_pb2.ToRadio(packet=pk5)), 'N 3000', 'O',
           'A ' + airc(BC, X, 0x2001, mesh_pb2.Data(portnum=portnums_pb2.TEXT_MESSAGE_APP, payload=b'nc hello'), NCH).hex(), 'D']

# (1.39) private messages (public-key encryption), judged with the cryptography library's X25519 and AES-CCM
import hashlib
from cryptography.hazmat.primitives.asymmetric.x25519 import X25519PrivateKey, X25519PublicKey
from cryptography.hazmat.primitives.ciphers.aead import AESCCM
from cryptography.hazmat.primitives import serialization
def rawpub(k): return k.public_key().public_bytes(serialization.Encoding.Raw, serialization.PublicFormat.Raw)
OWNPRIV = bytes(range(1, 33)); YN, ZN = 0x55667788, 0x0a0b0c0d
own = X25519PrivateKey.from_private_bytes(OWNPRIV); OWNPUB = rawpub(own)
ykey = X25519PrivateKey.from_private_bytes(bytes(range(100, 132))); YPUB = rawpub(ykey)
zkey = X25519PrivateKey.from_private_bytes(bytes(range(150, 182)))
def shared(priv, pub): return hashlib.sha256(priv.exchange(X25519PublicKey.from_public_bytes(pub))).digest()
def pki_air(to, frm, pid, data, priv, pub, extra=0x01020304, ack=True):
    nonce = struct.pack('<III', pid, extra, frm) + b'\0'
    body = AESCCM(shared(priv, pub), tag_length=8).encrypt(nonce, data.SerializeToString(), None) + struct.pack('<I', extra)
    return struct.pack('<IIIBBBB', to, frm, pid, 3 | (8 if ack else 0) | (3 << 5), 0, 0, 0x44) + body
def pki_open(b, priv, pub):
    to, frm, pid, flags, h, nh, relay = struct.unpack('<IIIBBBB', b[:16])
    body = b[16:]; extra = body[-4:]
    nonce = struct.pack('<I', pid) + extra + struct.pack('<I', frm) + b'\0'
    return dict(to=to, frm=frm, id=pid, hash=h), mesh_pb2.Data.FromString(AESCCM(shared(priv, pub), tag_length=8).decrypt(nonce, body[:-4], None))
yu = mesh_pb2.User(id='!55667788', long_name='Oak Ridge', short_name='ORN', hw_model=43, public_key=YPUB)
pkp = mesh_pb2.MeshPacket(to=YN, id=0xD1, want_ack=True, pki_encrypted=True, public_key=YPUB,
                          decoded=mesh_pb2.Data(portnum=portnums_pb2.TEXT_MESSAGE_APP, payload=b'private from app'))
pkn = mesh_pb2.MeshPacket(to=0x0eeeeeee, id=0xD2, want_ack=True, pki_encrypted=True,
                          decoded=mesh_pb2.Data(portnum=portnums_pb2.TEXT_MESSAGE_APP, payload=b'no key'))
script += ['K ' + OWNPRIV.hex(), 'N 600000', 'O', T(mesh_pb2.ToRadio(want_config_id=4444)), 'D',
           'A ' + airc(BC, YN, 0x3001, mesh_pb2.Data(portnum=portnums_pb2.NODEINFO_APP, payload=yu.SerializeToString()), NCH).hex(), 'D',
           T(mesh_pb2.ToRadio(want_config_id=4545)), 'D',
           T(mesh_pb2.ToRadio(packet=pkp)), 'D', 'N 3000', 'O',
           'A ' + pki_air(ME, YN, 0x3002, mesh_pb2.Data(portnum=portnums_pb2.TEXT_MESSAGE_APP, payload=b'private to you'), ykey, OWNPUB).hex(), 'D', 'N 3000', 'O',
           'A ' + pki_air(ME, ZN, 0x3003, mesh_pb2.Data(portnum=portnums_pb2.TEXT_MESSAGE_APP, payload=b'who am i'), zkey, OWNPUB).hex(), 'N 3000', 'O',
           T(mesh_pb2.ToRadio(packet=pkn)), 'D']

# (1.40) the private key from the app (Settings > Security), as the official iOS app sends it to its own radio: an
# AdminMessage set_config with the whole security section, to and from the radio's own number, want_ack, ADMIN_APP.
NEWPRIV = bytes.fromhex('a8' + '5f' * 30 + '4b')
newpub = rawpub(X25519PrivateKey.from_private_bytes(NEWPRIV))
def admin_pkt(pid, adm, to=ME):
    pk = mesh_pb2.MeshPacket(to=to, id=pid, want_ack=True, priority=mesh_pb2.MeshPacket.RELIABLE,
                             decoded=mesh_pb2.Data(portnum=portnums_pb2.ADMIN_APP, payload=adm.SerializeToString()))
    setattr(pk, 'from', ME)
    return T(mesh_pb2.ToRadio(packet=pk))
secset = config_pb2.Config.SecurityConfig(public_key=newpub, private_key=NEWPRIV, serial_enabled=True, admin_channel_enabled=False)
script += [admin_pkt(0xE1, admin_pb2.AdminMessage(set_config=config_pb2.Config(security=secset))), 'D',
           T(mesh_pb2.ToRadio(want_config_id=4646)), 'D',
           admin_pkt(0xE2, admin_pb2.AdminMessage(set_config=config_pb2.Config(security=secset), session_passkey=b'12345678')), 'D',
           admin_pkt(0xE3, admin_pb2.AdminMessage(set_config=config_pb2.Config(security=config_pb2.Config.SecurityConfig(private_key=NEWPRIV[:16])))), 'D',
           admin_pkt(0xE4, admin_pb2.AdminMessage(reboot_seconds=5)), 'D',
           admin_pkt(0xE5, admin_pb2.AdminMessage(set_owner=mesh_pb2.User(long_name='Taken Over'))), 'D',
           admin_pkt(0xE6, admin_pb2.AdminMessage(set_config=config_pb2.Config(lora=config_pb2.Config.LoRaConfig(tx_power=30)))), 'D',
           admin_pkt(0xE7, admin_pb2.AdminMessage(factory_reset_config=1)), 'D',
           admin_pkt(0xE8, admin_pb2.AdminMessage(get_config_request=admin_pb2.AdminMessage.SECURITY_CONFIG)), 'D',
           T(mesh_pb2.ToRadio(want_config_id=4747)), 'D']
exec(open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'session141.py')).read())

# run the whole script (twice: the first run finds the frame that ECHO55 repeats)
def runall(lines):
    txt = ''.join(l + '\nM\n' for l in lines)
    out = subprocess.run([HARNESS], input=txt, capture_output=True, text=True).stdout.split('\n')
    res, cur = [], []
    for l in out:
        if l == 'M': res.append(cur); cur = []
        elif l: cur.append(l)
    return res
cut = script.index('ECHO55')
first = runall(script[:cut])
out_frames = {}
for g in first:
    for x in g:
        if x.startswith('O '):
            h, d = unair(bytes.fromhex(x[2:])); out_frames[h['id']] = (x[2:], d)
f55 = bytearray(bytes.fromhex(out_frames[0x55][0])); f55[12] = (f55[12] & ~7) | 2; f55[15] = 0x44
script[cut] = 'A ' + bytes(f55).hex()
steps = list(zip(script, runall(script)))
def fr(got): return [mesh_pb2.FromRadio.FromString(bytes.fromhex(g[2:])) for g in got if g.startswith('F ')]
def outs(got):                                   # frames on a channel (private ones, hash 0, are opened with pki_open)
    return [unair(bytes.fromhex(g[2:])) for g in got if g.startswith('O ') and bytes.fromhex(g[2:])[12 + 1] != 0]
S = iter(steps)
# 1: the configuration
_, g = next(S); check(g == ['R 1'], 'want_config accepted'); _, g = next(S); f = fr(g)
kinds = [x.WhichOneof('payload_variant') for x in f]
print('config sequence:', kinds[0], kinds[1], kinds[2], '...', len(kinds), 'messages, last', kinds[-1])
check(kinds[:3] == ['my_info', 'node_info', 'metadata'], 'starts my_info, node_info, metadata')
check(kinds[3:11] == ['channel'] * 8, '8 channels'); check(kinds[11:19] == ['config'] * 8, '8 config sections')
check(kinds[19:32] == ['moduleConfig'] * 13, '13 module sections'); check(kinds[32:] == ['config_complete_id'], 'then complete (no nodes yet)')
check(f[-1].config_complete_id == 4242, 'complete id echoes the request')
check(f[0].my_info.my_node_num == ME and f[0].my_info.min_app_version == 30200, 'my_info')
check(f[1].node_info.num == ME and f[1].node_info.user.long_name == 'NightGlass RedFish' and f[1].node_info.user.short_name == 'RF', 'own node')
check(f[1].node_info.user.role == config_pb2.Config.DeviceConfig.CLIENT_MUTE and f[1].node_info.user.hw_model == mesh_pb2.M5STACK_CARDPUTER_ADV, 'own role/hw (1.41: M5STACK_CARDPUTER_ADV)')
check(f[2].metadata.firmware_version.startswith('2.7.26.ns') and f[2].metadata.excluded_modules & 0x8000 and f[2].metadata.hasBluetooth and f[2].metadata.hw_model == mesh_pb2.M5STACK_CARDPUTER_ADV, 'metadata')
check(f[3].channel.index == 0 and f[3].channel.role == channel_pb2.Channel.PRIMARY and f[3].channel.settings.psk == b'\x01', 'channel 0 public')
check(all(f[3+i].channel.index == i and f[3+i].channel.role == channel_pb2.Channel.DISABLED for i in range(1, 8)), 'channels 1-7 off')
secs = [x.config.WhichOneof('payload_variant') for x in f[11:19]]
check(secs == ['device', 'position', 'power', 'network', 'display', 'lora', 'bluetooth', 'security'], 'config sections ' + str(secs))
lora = f[16].config.lora
check(lora.use_preset and lora.modem_preset == config_pb2.Config.LoRaConfig.LONG_FAST and lora.region == config_pb2.Config.LoRaConfig.US and lora.hop_limit == 3 and lora.tx_enabled and lora.tx_power == 22, 'lora config')
check(f[11].config.device.role == config_pb2.Config.DeviceConfig.CLIENT_MUTE, 'device role')
mods = [x.moduleConfig.WhichOneof('payload_variant') for x in f[19:32]]
check(len(set(mods)) == 13 and None not in mods, 'module sections all known: ' + str(mods))
check(len(set(x.id for x in f)) == len(f), 'FromRadio ids distinct')
# 2: a text from a node, to the phone
_, g = next(S); check(g == ['X 3'], 'text from node read: %s' % g); _, g = next(S); f = fr(g)
check(len(f) == 1 and f[0].packet.decoded.payload == 'héllo 👋'.encode() and getattr(f[0].packet, 'from') == X and f[0].packet.to == BC and f[0].packet.id == 0x1001, 'text passed to the phone unchanged')
check(f[0].packet.rx_rssi == -90 and abs(f[0].packet.rx_snr - 6.5) < 1e-6 and f[0].packet.hop_start == 3, 'rx details')
# 3: nodeinfo with want_response -> our nodeinfo to that node
_, g = next(S); check(g == ['X 4'], 'nodeinfo read'); _, g = next(S); o = outs(g)
check(len(o) == 1 and o[0][0]['to'] == X and o[0][1].portnum == portnums_pb2.NODEINFO_APP and mesh_pb2.User.FromString(o[0][1].payload).long_name == 'NightGlass RedFish', 'answers who-are-you with our User')
check(o and o[0][0]['hash'] == HASH and o[0][0]['frm'] == ME and o[0][0]['hop'] == 3 and o[0][0]['start'] == 3, 'header of our packet')
# 4,5: the app sends a broadcast text
_, g = next(S); check(g == ['R 2'], 'phone packet accepted'); _, g = next(S); f = fr(g)
check(len(f) >= 1 and f[0].WhichOneof('payload_variant') == 'queueStatus' and f[0].queueStatus.mesh_packet_id == 0x55 and f[0].queueStatus.res == 0 and f[0].queueStatus.maxlen == 4, 'queue status for it')
next(S); _, g = next(S); o = outs(g)
check(len(o) == 1 and o[0][0]['id'] == 0x55 and o[0][0]['to'] == BC and not o[0][0]['ack'] and o[0][1].payload == b'hi from app', 'the app text goes on the air with its id, no ack asked for on the air (1.46)')
# 6: heard relayed -> routing NONE to the phone
_, g = next(S); check(g == ['X 2'], 'own packet heard relayed: %s' % g); _, g = next(S); f = fr(g)
r = [x for x in f if x.WhichOneof('payload_variant') == 'packet' and x.packet.decoded.portnum == portnums_pb2.ROUTING_APP]
check(len(r) == 1 and r[0].packet.decoded.request_id == 0x55 and mesh_pb2.Routing.FromString(r[0].packet.decoded.payload).error_reason == 0 and mesh_pb2.Routing.FromString(r[0].packet.decoded.payload).HasField('error_reason'), 'implicit ack reaches the app')
# 7: a DM and its explicit ack
_, g = next(S); _, g = next(S); next(S); _, g = next(S); o = outs(g)
check(len(o) == 1 and o[0][0]['to'] == X and o[0][0]['id'] == 0x66, 'DM on the air')
_, g = next(S); check(g == ['X 6'], 'routing ack recognised: %s' % g); _, g = next(S); f = fr(g)
r = [x for x in f if x.WhichOneof('payload_variant') == 'packet' and x.packet.decoded.portnum == portnums_pb2.ROUTING_APP]
check(len(r) == 1 and r[0].packet.decoded.request_id == 0x66 and getattr(r[0].packet, 'from') == X, 'the ack itself reaches the app (once)')
# 8: a DM to us asking for an ack
_, g = next(S); check(g == ['X 3'], 'DM read'); _, g = next(S); next(S); _, g = next(S); o = outs(g)
check(len(o) == 1 and o[0][0]['to'] == X and o[0][1].portnum == portnums_pb2.ROUTING_APP and o[0][1].request_id == 0x77 and mesh_pb2.Routing.FromString(o[0][1].payload).error_reason == 0, 'we acknowledge a DM')
# 9: nodes only
_, g = next(S); _, g = next(S); f = fr(g); kinds = [x.WhichOneof('payload_variant') for x in f]
check(kinds == ['node_info', 'node_info', 'config_complete_id'] and f[-1].config_complete_id == 69421, 'nodes-only: ' + str(kinds))
check(f[1].node_info.num == X and f[1].node_info.user.long_name == 'Base Camp' and f[1].node_info.HasField('hops_away') and f[1].node_info.hops_away == 0, 'other node with name and hops')
# 10: config only
_, g = next(S); _, g = next(S); f = fr(g); kinds = [x.WhichOneof('payload_variant') for x in f]
check('node_info' in kinds and kinds.count('node_info') == 1 and kinds[-1] == 'config_complete_id' and f[-1].config_complete_id == 69420, 'config-only leaves out other nodes')
# 11: channel 1 refused
_, g = next(S); _, g = next(S); f = fr(g)
r = [x for x in f if x.WhichOneof('payload_variant') == 'packet']
check(len(r) == 1 and mesh_pb2.Routing.FromString(r[0].packet.decoded.payload).error_reason == mesh_pb2.Routing.NO_CHANNEL and r[0].packet.decoded.request_id == 0x99, 'channel 1 refused with NO_CHANNEL')
# 13: no relay heard: three tries, then MAX_RETRANSMIT
_, g = next(S); _, g = next(S); tries = 0
for _ in range(8):
    ln, g = next(S); tries += len([o for o in outs(g) if o[0]['id'] == 0x88])
check(tries == 3, 'three tries, got %d' % tries)
_, g = next(S); f = fr(g)
r = [x for x in f if x.WhichOneof('payload_variant') == 'packet' and x.packet.decoded.portnum == portnums_pb2.ROUTING_APP]
check(len(r) == 1 and mesh_pb2.Routing.FromString(r[0].packet.decoded.payload).error_reason == mesh_pb2.Routing.MAX_RETRANSMIT and r[0].packet.decoded.request_id == 0x88, 'failure reported to the app')
# 14: the phone's location is not sent while sharing is off; the app is told
_, g = next(S); check(g == ['R 7'], 'phone location refused: %s' % g); _, g = next(S); f = fr(g)
r = [x for x in f if x.WhichOneof('payload_variant') == 'packet']
check(len(r) == 1 and r[0].packet.decoded.request_id == 0xA1 and mesh_pb2.Routing.FromString(r[0].packet.decoded.payload).error_reason == mesh_pb2.Routing.BAD_REQUEST, 'the app hears why')
next(S); _, g = next(S); check(not [o for o in outs(g) if o[1].portnum == portnums_pb2.POSITION_APP], 'no position on the air')
# 15: sharing on: rounded, no height
next(S); _, g = next(S); check(g == ['R 2'], 'phone location taken with sharing on'); next(S); next(S); _, g = next(S)
o = [x for x in outs(g) if x[0]['id'] == 0xA2]
pp = mesh_pb2.Position.FromString(o[0][1].payload) if o else None
check(pp is not None and pp.precision_bits == 13 and not pp.HasField('altitude') and pp.latitude_i != 401234567 and abs(pp.latitude_i - 401234567) < (1 << 19), 'rounded to 13 bits, no height')
_, g = next(S); check(g == ['R 5'], 'heartbeat'); _, g = next(S)
_, g = next(S); check(g == ['R 4'], 'disconnect'); _, g = next(S); check(g == [], 'nothing after disconnect')
_, g = next(S); check(g == ['C 1'], 'NCMesh set')
_, g = next(S); _, g = next(S); f = fr(g)
ch = [x.channel for x in f if x.WhichOneof('payload_variant') == 'channel']
check(len(ch) == 8 and ch[1].index == 1 and ch[1].role == channel_pb2.Channel.SECONDARY and ch[1].settings.name == 'NCMesh' and
      ch[1].settings.psk == b'\x01' and all(c.role == channel_pb2.Channel.DISABLED for c in ch[2:]), 'channel 1: NCMesh, secondary, public key')
_, g = next(S); check(g == ['R 2'], 'app text on channel 1 taken'); next(S); _, g = next(S)
o = [x for x in outs(g) if x[0]['id'] == 0xC1]
check(len(o) == 1 and o[0][0]['hash'] == NCH and o[0][1].payload == b'on ncmesh', 'sent on NCMesh (hash 0x3c), readable with the public key')
_, g = next(S); check(g == ['X 3'], 'NCMesh text heard (a text)'); _, g = next(S); f = fr(g)
pk = [x.packet for x in f if x.WhichOneof('payload_variant') == 'packet' and x.packet.decoded.payload == b'nc hello']
check(len(pk) == 1 and pk[0].channel == 1, 'given to the app on channel 1')
# (1.39) private messages
_, g = next(S); check(g == ['K 1'], 'keys set'); next(S); next(S); next(S); _, g = next(S); f = fr(g)
own_user = [x.node_info.user for x in f if x.WhichOneof('payload_variant') == 'node_info' and x.node_info.num == ME]
check(len(own_user) == 1 and own_user[0].public_key == OWNPUB, 'own node card carries the public key (X25519 of the private key)')
sec = [x.config.security for x in f if x.WhichOneof('payload_variant') == 'config' and x.config.WhichOneof('payload_variant') == 'security']
check(len(sec) == 1 and sec[0].public_key == OWNPUB and sec[0].private_key == OWNPRIV, 'security settings: the public key and (1.40) the private one')
_, g = next(S); check(g == ['X 4'], 'a node card with a key, on NCMesh: %s' % g); next(S)
next(S); _, g = next(S); f = fr(g)
yn = [x.node_info for x in f if x.WhichOneof('payload_variant') == 'node_info' and x.node_info.num == YN]
check(len(yn) == 1 and yn[0].user.public_key == YPUB, 'node list gives the app its key')
_, g = next(S); check(g == ['R 2'], 'private message from the app taken: %s' % g); next(S); next(S); _, g = next(S)
o = [x for x in g if x.startswith('O ')]
pk_out = [bytes.fromhex(x[2:]) for x in o if struct.unpack('<I', bytes.fromhex(x[2:])[8:12])[0] == 0xD1]
ok = False
if pk_out:
    h, d = pki_open(pk_out[0], ykey, OWNPUB)
    ok = h['hash'] == 0 and h['to'] == YN and d.payload == b'private from app' and d.portnum == portnums_pb2.TEXT_MESSAGE_APP
check(ok, 'on the air: channel hash 0, opened by its addressee with the reference library')
_, g = next(S); check(g == ['X 3'], 'private text heard: %s' % g); _, g = next(S); f = fr(g)
pk = [x.packet for x in f if x.WhichOneof('payload_variant') == 'packet' and x.packet.decoded.payload == b'private to you']
check(len(pk) == 1 and pk[0].pki_encrypted and pk[0].public_key == YPUB and pk[0].channel == 0, 'given to the app as private, with the sender key')
next(S); _, g = next(S)
acks = [o for o in outs(g) if o[1].portnum == portnums_pb2.ROUTING_APP and o[1].request_id == 0x3002]
check(len(acks) == 1 and acks[0][0]['hash'] == NCH and mesh_pb2.Routing.FromString(acks[0][1].payload).error_reason == mesh_pb2.Routing.NONE,
      'acknowledged on NCMesh, where Oak Ridge was heard')
_, g = next(S); check(g == ['X 0'], 'private text from a node with no key known: not read: %s' % g); next(S); _, g = next(S)
naks = [o for o in outs(g) if o[1].portnum == portnums_pb2.ROUTING_APP and o[1].request_id == 0x3003]
check(len(naks) == 1 and mesh_pb2.Routing.FromString(naks[0][1].payload).error_reason == mesh_pb2.Routing.PKI_UNKNOWN_PUBKEY and naks[0][0]['to'] == ZN,
      'answered PKI_UNKNOWN_PUBKEY, so it sends its key')
_, g = next(S); check(g == ['R 3'], 'private asked with no key: refused: %s' % g); _, g = next(S); f = fr(g)
r = [x for x in f if x.WhichOneof('payload_variant') == 'packet' and x.packet.decoded.portnum == portnums_pb2.ROUTING_APP and x.packet.decoded.request_id == 0xD2]
check(len(r) == 1 and mesh_pb2.Routing.FromString(r[0].packet.decoded.payload).error_reason == mesh_pb2.Routing.PKI_SEND_FAIL_PUBLIC_KEY, 'the app hears that the key is missing (1.46: 39, as stock)')
# (1.40) the private key set from the app
def admin_answers(f, rid):
    r = [x.packet for x in f if x.WhichOneof('payload_variant') == 'packet' and x.packet.decoded.portnum == portnums_pb2.ADMIN_APP
         and x.packet.decoded.request_id == rid and getattr(x.packet, 'from') == ME and x.packet.to == ME]
    return [admin_pb2.AdminMessage.FromString(p.decoded.payload) for p in r]
def routing_for(f, rid):
    r = [x for x in f if x.WhichOneof('payload_variant') == 'packet' and x.packet.decoded.portnum == portnums_pb2.ROUTING_APP and x.packet.decoded.request_id == rid]
    return [mesh_pb2.Routing.FromString(x.packet.decoded.payload).error_reason for x in r]
_, g = next(S); check(g == ['R 8'], 'Security: a new private key taken: %s' % g); _, g = next(S)
check(routing_for(fr(g), 0xE1) == [mesh_pb2.Routing.NONE], 'acknowledged to the app')
next(S); _, g = next(S); f = fr(g)
sec = [x.config.security for x in f if x.WhichOneof('payload_variant') == 'config' and x.config.WhichOneof('payload_variant') == 'security']
own_user = [x.node_info.user for x in f if x.WhichOneof('payload_variant') == 'node_info' and x.node_info.num == ME]
check(len(sec) == 1 and sec[0].private_key == NEWPRIV and sec[0].public_key == newpub, 'the app reads back the new key pair (the public key as the reference library derives it)')
check(len(own_user) == 1 and own_user[0].public_key == newpub, 'own node card carries the new public key')
_, g = next(S); check(g == ['R 9'], 'the same key again (with a session passkey): nothing to change: %s' % g); _, g = next(S)
check(routing_for(fr(g), 0xE2) == [mesh_pb2.Routing.NONE], 'still acknowledged')
_, g = next(S); check(g == ['R 12'], 'a 16-byte key refused: %s' % g); _, g = next(S)
check(routing_for(fr(g), 0xE3) == [mesh_pb2.Routing.BAD_REQUEST], 'the app hears BAD_REQUEST')
# (1.41) the rest: firmware / system messages refused NOT_AUTHORIZED; a partial owner taken (as Meshtastic: only the
# names given change); a LoRa section that is not LongFast/US refused; a get answered with the matching response
for rid, what, res, err in ((0xE4, 'reboot (1.46: taken)', 'R 14', mesh_pb2.Routing.NONE), (0xE5, 'set_owner (long name only)', 'R 10', mesh_pb2.Routing.NONE),
                            (0xE6, 'set_config lora (power only, no preset)', 'R 12', mesh_pb2.Routing.BAD_REQUEST),
                            (0xE7, 'factory reset', 'R 12', mesh_pb2.Routing.NOT_AUTHORIZED), (0xE8, 'get_config_request security', 'R 11', mesh_pb2.Routing.NONE)):
    _, g = next(S); check(g == [res], '%s: %s' % (what, g)); _, g = next(S)
    check(routing_for(fr(g), rid) == [err], '%s: routing %s' % (what, routing_for(fr(g), rid)))
    if rid == 0xE8:
        a = admin_answers(fr(g), 0xE8)
        check(len(a) == 1 and a[0].get_config_response.security.private_key == NEWPRIV and len(a[0].session_passkey) == 8,
              'get_config security answered: the key pair, a session passkey')
next(S); _, g = next(S); f = fr(g)
sec = [x.config.security for x in f if x.WhichOneof('payload_variant') == 'config' and x.config.WhichOneof('payload_variant') == 'security']
own_user = [x.node_info.user for x in f if x.WhichOneof('payload_variant') == 'node_info' and x.node_info.num == ME]
lora = [x.config.lora for x in f if x.WhichOneof('payload_variant') == 'config' and x.config.WhichOneof('payload_variant') == 'lora']
check(sec and sec[0].private_key == NEWPRIV and own_user and own_user[0].long_name == 'Taken Over' and own_user[0].short_name == 'RF' and lora and lora[0].tx_power == 22,
      'after them: key and power unchanged, the long name taken, the short one kept')
run141(S)
print('FAILS', fails)
sys.exit(1 if fails else 0)
