# (1.47.1) What became of a private text while the phone was away, read with Meshtastic's own classes: a stock node keeps its
# routing packets for the app and gives them after the reconnection (tools/mt_bench/run.sh stock_phone_away); here the last
# word on each text is given then, once. The apps show "delivered to recipient" by a packet from the addressee, for the
# id the app gave the text. Run from session146.py, on the same node; Wolf Den (session1452.py) is the other end.
def app_leaves(): step(T(mesh_pb2.ToRadio(disconnect=True)))
def app_back(rid, test):
    step(T(mesh_pb2.ToRadio(want_config_id=rid))); step('D', test)
def told_after(pid, want, what): return lambda g: check(routing_pkts(g, pid) == want, '%s: %s' % (what, routing_pkts(g, pid)))
DELIVERED, PASSED_ON = [(WN, ME, mesh_pb2.Routing.NONE)], [(ME, ME, mesh_pb2.Routing.NONE)]
# --- 1034f173 of 22 December: relayed while the app looks on, confirmed 72 s after the phone had gone
step(dm(0x14710, b'the phone goes away'), any_res('(1.47.1) a private message, then the phone goes away')); step('D'); step('O')
step(relay_copy(0x14710)); step('D', told_after(0x14710, PASSED_ON, 'the app hears "relayed"'))
app_leaves()
step(wd_ack(0x14710, 0x14730), any_res('confirmed while the phone is away'))
step('D', lambda g: check(not fr(g), 'nothing goes to a phone that is not there'))
def order(g):
    f = fr(g); done = [i for i, x in enumerate(f) if x.WhichOneof('payload_variant') == 'config_complete_id']
    at = [i for i, x in enumerate(f) if x.WhichOneof('payload_variant') == 'packet' and x.packet.decoded.request_id == 0x14710]
    check(routing_pkts(g, 0x14710) == DELIVERED, 'back again: the confirmation, from the addressee, for the app\'s own id: %s' % routing_pkts(g, 0x14710))
    check(len(done) == 1 and len(at) == 1 and at[0] > done[0], 'after the configuration, as a stock node')
app_back(7101, order)
app_leaves(); app_back(7102, told_after(0x14710, [], 'said once: not again at the next connection'))
# --- relayed and confirmed, both while it was away: the last word only
step(dm(0x14711, b'both while away'), any_res('another')); step('D'); app_leaves(); step('N 5000'); step('O')
step(relay_copy(0x14711)); step(wd_ack(0x14711, 0x14731))
app_back(7103, told_after(0x14711, DELIVERED, 'only "delivered", not "relayed" after it'))
# --- nobody answers, and the phone is away when the tries end
step(dm(0x14712, b'nobody, and nobody looking'), any_res('a third')); step('D'); app_leaves()
for i in range(40): step('N 15000'); step('O')
app_back(7104, told_after(0x14712, [(ME, ME, mesh_pb2.Routing.MAX_RETRANSMIT)], 'the failure is told too'))
app_leaves()
step(wd_ack(0x14712, 0x14732), any_res('and its confirmation after all, away again'))
app_back(7105, told_after(0x14712, DELIVERED, 'which the app gets as well'))
