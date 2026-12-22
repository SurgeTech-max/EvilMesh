# (1.45.2) Direct messages from the app as Meshtastic 2.7.26 handles them, read with Meshtastic's own classes: heard
# passed on by a relay = "relayed" (a routing packet from this node to itself, request_id the app's id) and no more
# tries; the real acknowledgement after that, and after a "failed", still given to the app; a refusal with error 6
# (NO_CHANNEL) given to the app with a ClientNotification saying why, and not tried again. Run from session1451.py.
# (1.45.3) After the relay's copy the tries go on until the acknowledgement; what the app is told stays the same.
WN = 0x0dd0beef                                       # "Wolf Den": a node with a key
wkey = X25519PrivateKey.from_private_bytes(bytes(range(200, 232))); WPUB = rawpub(wkey)
wu = mesh_pb2.User(id='!0dd0beef', long_name='Wolf Den', short_name='WD', hw_model=43, public_key=WPUB)
def any_res(what):
    def f(g): check(len(g) == 1, '%s: %s' % (what, g))
    return f
def routing_pkts(g, rid):                             # (from, to, error) of each routing packet the app is given for rid
    r = []
    for x in fr(g):
        if x.WhichOneof('payload_variant') == 'packet' and x.packet.decoded.portnum == portnums_pb2.ROUTING_APP \
                and x.packet.decoded.request_id == rid:
            r.append((getattr(x.packet, 'from'), x.packet.to, mesh_pb2.Routing.FromString(x.packet.decoded.payload).error_reason))
    return r
def tries_to(g, pid):                                 # this node's frames with this id
    return len([1 for x in g if x.startswith('O ') and struct.unpack('<I', bytes.fromhex(x[2:])[8:12])[0] == pid])
def relay_copy(pid, relay=0x78):                      # the relay's copy of this node's private frame: one hop fewer
    return 'A ' + (struct.pack('<IIIBBBB', WN, ME, pid, 2 | 8 | (3 << 5), 0, 0, relay) + bytes(range(40))).hex()
def wd_ack(rid, pid, err=mesh_pb2.Routing.NONE):     # Wolf Den's answer, private (as 2.7 answers a private message)
    rt = mesh_pb2.Routing(error_reason=err)
    return 'A ' + pki_air(ME, WN, pid, mesh_pb2.Data(portnum=portnums_pb2.ROUTING_APP, payload=rt.SerializeToString(), request_id=rid),
                          wkey, newpub, ack=False).hex()
def dm(pid, text):
    return T(mesh_pb2.ToRadio(packet=mesh_pb2.MeshPacket(to=WN, id=pid, want_ack=True, pki_encrypted=True, public_key=WPUB,
             decoded=mesh_pb2.Data(portnum=portnums_pb2.TEXT_MESSAGE_APP, payload=text))))

step('A ' + air(BC, WN, 0x14520, mesh_pb2.Data(portnum=portnums_pb2.NODEINFO_APP, payload=wu.SerializeToString())).hex(),
     any_res('Wolf Den\'s card, with its key'))
step('D')
# --- relayed, then its acknowledgement
step(dm(0x14521, b'through the relay'), any_res('a private message from the app'))
step('D')
step('O', lambda g: check(tries_to(g, 0x14521) >= 1, 'sent: %d tries (the harness moves 3 s on after each frame)' % tries_to(g, 0x14521)))
step(relay_copy(0x14521), any_res('relay ..78 passes it on'))
step('D', lambda g: check(routing_pkts(g, 0x14521) == [(ME, ME, mesh_pb2.Routing.NONE)],
                          'the app hears "relayed" as Meshtastic tells it (from = to = this node, NONE): %s' % routing_pkts(g, 0x14521)))
step('N 30000')
# (1.45.3) the tries go on after the relay's copy (1.45.2 stopped: c2c84cf5 and others never arrived); the app is not
# told "relayed" again, nor MAX_RETRANSMIT
step('O', lambda g: check(tries_to(g, 0x14521) >= 1, '(1.45.3) tried again after the relay\'s copy: %d' % tries_to(g, 0x14521)))
step('D', lambda g: check(routing_pkts(g, 0x14521) == [], 'the app told nothing more meanwhile: %s' % routing_pkts(g, 0x14521)))
step(wd_ack(0x14521, 0x14530), any_res('Wolf Den\'s acknowledgement of a later try'))
step('D', lambda g: check(routing_pkts(g, 0x14521) == [(WN, ME, mesh_pb2.Routing.NONE)],
                          'given to the app from Wolf Den (the apps: "delivered" / "received"): %s' % routing_pkts(g, 0x14521)))
step('N 120000')
step('O', lambda g: check(tries_to(g, 0x14521) == 0, 'no try after the acknowledgement: %d' % tries_to(g, 0x14521)))
# --- failed, then its acknowledgement after all
step(dm(0x14522, b'nobody answers'), any_res('another private message'))
step('D')
step('O', lambda g: check(tries_to(g, 0x14522) >= 1, 'sent'))
for i in range(36): step('N 15000'); step('O')           # (1.46.1: the late tries too, 6 to 8 minutes)
step('D', lambda g: check(routing_pkts(g, 0x14522) == [(ME, ME, mesh_pb2.Routing.MAX_RETRANSMIT)],
                          'no answer: MAX_RETRANSMIT for the app: %s' % routing_pkts(g, 0x14522)))
step(wd_ack(0x14522, 0x14531), any_res('Wolf Den\'s acknowledgement, late'))
step('D', lambda g: check(routing_pkts(g, 0x14522) == [(WN, ME, mesh_pb2.Routing.NONE)],
                          'the late acknowledgement given to the app all the same: %s' % routing_pkts(g, 0x14522)))
step(wd_ack(0x14522, 0x14532), any_res('the same acknowledgement once more (its own copy, relayed)'))
step('D', lambda g: check(len(routing_pkts(g, 0x14522)) <= 1, 'harmless: %s' % routing_pkts(g, 0x14522)))
# --- (1.46.1) relayed at every try, the tries over, then its acknowledgement: "relayed" must not stick
step(dm(0x14524, b'relayed to the end'), any_res('a private message relayed at every try'))
step('D')
told = []
def note_told(g): told.extend(routing_pkts(g, 0x14524))
for i in range(20):                                        # (1.46.1: the late tries too)
    step(relay_copy(0x14524), any_res('the relay\'s copy'))
    step('N 30000'); step('O'); step('D', note_told)
step('N 30000')
step('O', lambda g: check(tries_to(g, 0x14524) == 0, 'its tries are over'))
step('D', lambda g: check(told + routing_pkts(g, 0x14524) == [(ME, ME, mesh_pb2.Routing.NONE)],
                          '"relayed" said once, no failure after it: %s' % told))
step(wd_ack(0x14524, 0x14534), any_res('Wolf Den\'s acknowledgement after the last try'))
step('D', lambda g: check(routing_pkts(g, 0x14524) == [(WN, ME, mesh_pb2.Routing.NONE)],
                          'given to the app from Wolf Den, for the app\'s own number (the apps go from "relayed" to "delivered"): %s' % routing_pkts(g, 0x14524)))
# --- refused with error 6: told why, not tried again
step(dm(0x14523, b'old key over there'), any_res('a third'))
step('D')
step('O', lambda g: check(tries_to(g, 0x14523) >= 1, 'sent'))
rt6 = mesh_pb2.Routing(error_reason=mesh_pb2.Routing.NO_CHANNEL)
step('A ' + air(ME, WN, 0x14533, mesh_pb2.Data(portnum=portnums_pb2.ROUTING_APP, payload=rt6.SerializeToString(), request_id=0x14523)).hex(),
     any_res('Wolf Den refuses it: error 6 (it could not open it)'))
def told_why(g):
    check(routing_pkts(g, 0x14523) == [(WN, ME, mesh_pb2.Routing.NO_CHANNEL)], 'the refusal given to the app: %s' % routing_pkts(g, 0x14523))
    if 'clientNotification' not in mesh_pb2.FromRadio.DESCRIPTOR.fields_by_name:
        print('  (these classes have no ClientNotification: its check skipped)'); return
    n = [x.clientNotification for x in fr(g) if x.WhichOneof('payload_variant') == 'clientNotification']
    check(len(n) == 1 and n[0].reply_id == 0x14523 and n[0].level == mesh_pb2.LogRecord.WARNING and 'old key' in n[0].message
          and 'Wolf Den' in n[0].message and n[0].time > 0, 'a ClientNotification: why, and what to do: %s' % n)
step('D', told_why)
step('N 60000')
step('O', lambda g: check(tries_to(g, 0x14523) == 0, 'not tried again blindly: %d' % tries_to(g, 0x14523)))

exec(open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'session146.py')).read())   # (1.46) the parity features
