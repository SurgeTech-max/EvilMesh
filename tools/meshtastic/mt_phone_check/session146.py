# (1.46) What the app can do and see since 1.46, read with Meshtastic's own classes (docs/MESHTASTIC_PARITY.md). Run from
# session1452.py, on the same node.
FN = 0x0e0e0e0e                                       # "Firefly": a node with emoji in its names
fu = mesh_pb2.User(id='!0e0e0e0e', long_name='Caf\u00e9 Firefly \U0001F332', short_name='\U0001F332', hw_model=43)
def bc_air(frm, pid, d, **k): return 'A ' + air(BC, frm, pid, d, **k).hex()
def node_of(g, num):
    n = [x.node_info for x in fr(g) if x.WhichOneof('payload_variant') == 'node_info' and x.node_info.num == num]
    return n[-1] if n else None
step(T(mesh_pb2.ToRadio(want_config_id=6001)))
def first_sync(g):
    md = [x.metadata for x in fr(g) if x.WhichOneof('payload_variant') == 'metadata']
    mi = [x.my_info for x in fr(g) if x.WhichOneof('payload_variant') == 'my_info']
    check(len(md) == 1 and md[0].canShutdown and md[0].excluded_modules & 0x5D9E == 0x5D9E and not md[0].excluded_modules & 0x261,
          'metadata: can be switched off, the modules it lacks named; telemetry, canned messages, neighbours, MQTT kept')
    check(len(mi) == 1 and len(mi[0].device_id) == 16, 'my_info: a device id of 16 bytes')
step('D', first_sync)
step(bc_air(FN, 0x14600, mesh_pb2.Data(portnum=portnums_pb2.NODEINFO_APP, payload=fu.SerializeToString()))); step('D')
tm = telemetry_pb2.Telemetry(time=1800000000); tm.device_metrics.battery_level = 87; tm.device_metrics.voltage = 4.05
tm.device_metrics.channel_utilization = 3.5; tm.device_metrics.uptime_seconds = 999
step(bc_air(FN, 0x14601, mesh_pb2.Data(portnum=portnums_pb2.TELEMETRY_APP, payload=tm.SerializeToString())))
def heard_route(g):
    p = [x.packet for x in fr(g) if x.WhichOneof('payload_variant') == 'packet' and x.packet.id == 0x14601]
    check(len(p) == 1 and p[0].transport_mechanism == mesh_pb2.MeshPacket.TRANSPORT_LORA, 'a packet heard: over LoRa')
step('D', heard_route)
def flags(what, **want):
    def f(g):
        n = node_of(g, FN)
        ok = n is not None and all(getattr(n, k) == v for k, v in want.items())
        check(ok, '%s: %s' % (what, {k: getattr(n, k) for k in want} if n else 'not listed'))
    step(T(mesh_pb2.ToRadio(want_config_id=69421))); step('D', f)
def as_told(g):
    n = node_of(g, FN)
    check(n is not None and n.user.long_name == fu.long_name and n.user.short_name == fu.short_name, 'names with their accents and emoji')
    check(n is not None and n.device_metrics.battery_level == 87 and abs(n.device_metrics.voltage - 4.05) < 0.001
          and n.device_metrics.uptime_seconds == 999, "the node's battery and voltage in the node list")
step(T(mesh_pb2.ToRadio(want_config_id=69421))); step('D', as_told)
set_ok(0x14610, 'favourite set', 'R 13', set_favorite_node=FN); flags('favourite', is_favorite=True, is_ignored=False, is_muted=False)
set_ok(0x14611, 'mute switched on', 'R 13', toggle_muted_node=FN); flags('favourite and muted', is_favorite=True, is_muted=True)
set_ok(0x14612, 'mute switched off', 'R 13', toggle_muted_node=FN)
set_ok(0x14613, 'favourite taken off', 'R 13', remove_favorite_node=FN); flags('no marks', is_favorite=False, is_muted=False)
set_ok(0x14614, 'ignored', 'R 13', set_ignored_node=FN); flags('ignored', is_ignored=True)
step(bc_air(FN, 0x14602, mesh_pb2.Data(portnum=portnums_pb2.TEXT_MESSAGE_APP, payload=b'unheard')))
step('D', lambda g: check(not [x for x in fr(g) if x.WhichOneof('payload_variant') == 'packet' and x.packet.id == 0x14602], 'nothing from an ignored node reaches the app'))
set_ok(0x14615, 'no longer ignored', 'R 13', remove_ignored_node=FN)
# a channel's position setting is told as it works here, and taken
def precision(want):
    def f(g):
        c = [x.channel for x in fr(g) if x.WhichOneof('payload_variant') == 'channel' and x.channel.index == 0]
        check(len(c) == 1 and c[0].settings.HasField('module_settings') and c[0].settings.module_settings.position_precision == want,
              'the primary channel tells its position precision, %d: %s' % (want, c))
    return f
step(T(mesh_pb2.ToRadio(want_config_id=6002))); step('D', precision(13))
set_ok(0x14620, 'restart asked for', 'R 14', reboot_seconds=30)
set_ok(0x14621, 'and called off', 'R 14', reboot_seconds=-1)
set_ok(0x14622, 'node list cleared', 'R 13', nodedb_reset=False)
step(T(mesh_pb2.ToRadio(want_config_id=69421)))
step('D', lambda g: check([x.node_info.num for x in fr(g) if x.WhichOneof('payload_variant') == 'node_info'] == [ME], 'only this node is left in the list'))

# --- the settings pages that work since 1.46: set, then read back as the app does
def page(rid, what, test, kind): get(rid, 'read back: ' + what, test, get_config_request=getattr(admin_pb2.AdminMessage, kind))
set_ok(0x14630, 'fixed position', set_fixed_position=mesh_pb2.Position(latitude_i=361234567, longitude_i=-791234567, altitude=210))
page(0x14631, 'fixed, smart as set', lambda a: a.get_config_response.position.fixed_position and a.get_config_response.position.gps_mode == Cfg.PositionConfig.ENABLED
     and a.get_config_response.position.broadcast_smart_minimum_distance == 100, 'POSITION_CONFIG')
set_ok(0x14632, 'fixed position off', remove_fixed_position=True)
page(0x14633, 'not fixed', lambda a: not a.get_config_response.position.fixed_position, 'POSITION_CONFIG')
set_ok(0x14634, 'LoRa: 10 dBm, no gain, no MQTT packets', set_config=Cfg(lora=Lora(hop_limit=3, sx126x_rx_boosted_gain=False, ignore_mqtt=True, **dict(LF, tx_power=10))))
page(0x14635, 'gain off, MQTT ignored', lambda a: not a.get_config_response.lora.sx126x_rx_boosted_gain and a.get_config_response.lora.ignore_mqtt, 'LORA_CONFIG')
refused(0x14636, 'duty cycle override', set_config=Cfg(lora=Lora(hop_limit=3, override_duty_cycle=True, **LF)))
set_ok(0x14637, 'LoRa as before', set_config=Cfg(lora=Lora(hop_limit=3, sx126x_rx_boosted_gain=True, **LF)))
set_ok(0x14638, 'a PIN of its own', set_config=Cfg(bluetooth=Cfg.BluetoothConfig(enabled=True, mode=Cfg.BluetoothConfig.FIXED_PIN, fixed_pin=246810)))
page(0x14639, 'that PIN', lambda a: a.get_config_response.bluetooth.mode == Cfg.BluetoothConfig.FIXED_PIN and a.get_config_response.bluetooth.fixed_pin == 246810, 'BLUETOOTH_CONFIG')
refused(0x1463A, 'no PIN at all', set_config=Cfg(bluetooth=Cfg.BluetoothConfig(enabled=True, mode=Cfg.BluetoothConfig.NO_PIN)))
set_ok(0x1463D0, 'metric units', set_config=Cfg(display=Cfg.DisplayConfig(units=Cfg.DisplayConfig.METRIC)))
set_ok(0x1463B, 'imperial units', set_config=Cfg(display=Cfg.DisplayConfig(units=Cfg.DisplayConfig.IMPERIAL, use_12h_clock=True)))
page(0x1463C, 'imperial, 12-hour clock', lambda a: a.get_config_response.display.units == Cfg.DisplayConfig.IMPERIAL and a.get_config_response.display.use_12h_clock, 'DISPLAY_CONFIG')
set_ok(0x1463D, 'quick messages', set_canned_message_module_messages='Yes|No|At camp')
get(0x1463E, 'read back: quick messages', lambda a: a.get_canned_message_module_messages_response == 'Yes|No|At camp', get_canned_message_module_messages_request=True)
refused(0x1463F, 'quick messages: nine', set_canned_message_module_messages='a|b|c|d|e|f|g|h|i')
get(0x14640, 'the canned messages page', lambda a: a.get_module_config_response.canned_message.enabled, get_module_config_request=admin_pb2.AdminMessage.CANNEDMSG_CONFIG)
set_ok(0x14641, 'that page saved as it is', kind='R 11', set_module_config=module_config_pb2.ModuleConfig(canned_message=module_config_pb2.ModuleConfig.CannedMessageConfig(enabled=True)))
# "where are you", asked from the app while this device does not share its own place: only the question goes out
step(T(mesh_pb2.ToRadio(packet=mesh_pb2.MeshPacket(to=TN, id=0x14650, decoded=mesh_pb2.Data(portnum=portnums_pb2.POSITION_APP, want_response=True,
       payload=mesh_pb2.Position(latitude_i=361234567, longitude_i=-791234567).SerializeToString())))), res('R 2', 'a position asked for'))
step('D'); step('N 4000')
def only_question(g):
    p = [(h, d) for h, d in outs141(g) if h['id'] == 0x14650]
    check(len(p) == 1 and p[0][1].want_response and p[0][1].payload == b'', 'the question goes out, no place with it: %s' % p)
step('O', only_question)

# --- connections, neighbour info, MQTT through the phone
from meshtastic import mqtt_pb2
Mod = module_config_pb2.ModuleConfig
get(0x14660, 'connections: Bluetooth', lambda a: a.get_device_connection_status_response.bluetooth.is_connected
    and not a.get_device_connection_status_response.HasField('wifi'), get_device_connection_status_request=True)
set_ok(0x14661, 'neighbour info on', set_module_config=Mod(neighbor_info=Mod.NeighborInfoConfig(enabled=True, update_interval=60, transmit_over_lora=True)))
get(0x14662, 'neighbour info: too often is every 6 hours', lambda a: a.get_module_config_response.neighbor_info.enabled
    and a.get_module_config_response.neighbor_info.update_interval == 21600, get_module_config_request=admin_pb2.AdminMessage.NEIGHBORINFO_CONFIG)
NB1 = 0x0e0e0e01
step(bc_air(NB1, 0x14663, mesh_pb2.Data(portnum=portnums_pb2.TEXT_MESSAGE_APP, payload=b'next door', bitfield=1))); step('D'); step('N 100'); step('O')
step(T(mesh_pb2.ToRadio(packet=mesh_pb2.MeshPacket(to=ME, id=0x14664, decoded=mesh_pb2.Data(portnum=portnums_pb2.NEIGHBORINFO_APP, want_response=True)))),
     res('R 11', 'own neighbours asked for'))
def neighbours(g):
    p = [x.packet.decoded for x in fr(g) if x.WhichOneof('payload_variant') == 'packet' and x.packet.decoded.portnum == portnums_pb2.NEIGHBORINFO_APP]
    n = mesh_pb2.NeighborInfo.FromString(p[0].payload) if p else None
    check(n is not None and p[0].request_id == 0x14664 and n.node_id == ME and 0 < len(n.neighbors) <= 10, 'neighbours: %s' % n)
step('D', neighbours)
MQ = dict(enabled=True, address='broker.example', username='u', password='p', encryption_enabled=True, root='msh/TEST', proxy_to_client_enabled=True)
refused(0x14670, 'MQTT without the phone', set_module_config=Mod(mqtt=Mod.MQTTConfig(**dict(MQ, proxy_to_client_enabled=False))))
refused(0x14671, 'MQTT unencrypted', set_module_config=Mod(mqtt=Mod.MQTTConfig(**dict(MQ, encryption_enabled=False))))
refused(0x14672, 'MQTT with a map report', set_module_config=Mod(mqtt=Mod.MQTTConfig(**dict(MQ, map_reporting_enabled=True))))
set_ok(0x14673, 'MQTT through the phone', set_module_config=Mod(mqtt=Mod.MQTTConfig(**MQ)))
get(0x14674, 'MQTT page as set', lambda a: all(getattr(a.get_module_config_response.mqtt, k) == v for k, v in MQ.items()), get_module_config_request=admin_pb2.AdminMessage.MQTT_CONFIG)
def proxied(g): return [x.mqttClientProxyMessage for x in fr(g) if x.WhichOneof('payload_variant') == 'mqttClientProxyMessage']
def none_up(what): return lambda g: check(not proxied(g), what)
step(bc_air(NB1, 0x14675, mesh_pb2.Data(portnum=portnums_pb2.TEXT_MESSAGE_APP, payload=b'no uplink yet', bitfield=1)))
step('D', none_up('no channel with uplink on: nothing handed up'))
def lf(**k): return channel_pb2.Channel(index=0, role=channel_pb2.Channel.PRIMARY, settings=channel_pb2.ChannelSettings(psk=b'\x01', **k))
set_ok(0x14676, 'channel 0: uplink and downlink', set_channel=lf(uplink_enabled=True, downlink_enabled=True))
step(bc_air(NB1, 0x14677, mesh_pb2.Data(portnum=portnums_pb2.TEXT_MESSAGE_APP, payload=b'not for the internet', bitfield=0)))
step('D', none_up('a packet without its sender\'s OK is not handed up'))
UPD = mesh_pb2.Data(portnum=portnums_pb2.TEXT_MESSAGE_APP, payload=b'to the internet', bitfield=1)
step(bc_air(NB1, 0x14678, UPD))
def handed_up(g):
    p = proxied(g)
    check(len(p) == 1 and p[0].topic == 'msh/TEST/2/e/LongFast/!%08x' % ME and not p[0].retained, 'handed up under its topic: %s' % [x.topic for x in p])
    e = mqtt_pb2.ServiceEnvelope.FromString(p[0].data) if p else None
    k = e.packet if e else None
    check(k is not None and e.channel_id == 'LongFast' and e.gateway_id == '!%08x' % ME and getattr(k, 'from') == NB1 and k.id == 0x14678 and k.to == BC
          and k.WhichOneof('payload_variant') == 'encrypted' and k.channel == HASH and k.encrypted == air(BC, NB1, 0x14678, UPD)[16:], 'the envelope: the packet as heard, encrypted')
step('D', handed_up)
step('N 5000'); step('O')
def down(pid, text, chan='LongFast', gate='!0d0d0d0d', frm=0x0d0d0d0d, **k):
    f = air(BC, frm, pid, mesh_pb2.Data(portnum=portnums_pb2.TEXT_MESSAGE_APP, payload=text, bitfield=1))
    pk = mesh_pb2.MeshPacket(to=BC, id=pid, channel=HASH, encrypted=f[16:], hop_limit=3, hop_start=3)
    setattr(pk, 'from', frm)
    env = mqtt_pb2.ServiceEnvelope(packet=pk, channel_id=chan, gateway_id=gate)
    return T(mesh_pb2.ToRadio(mqttClientProxyMessage=mesh_pb2.MqttClientProxyMessage(topic='msh/TEST/2/e/%s/%s' % (chan, gate), data=env.SerializeToString())))
def texts_in(g): return [x.packet for x in fr(g) if x.WhichOneof('payload_variant') == 'packet' and x.packet.decoded.portnum == portnums_pb2.TEXT_MESSAGE_APP]
step(down(0x14680, b'from far away'), res('R 15', 'a packet from the server'))
def came_down(g):
    t = texts_in(g)
    check(len(t) == 1 and t[0].decoded.payload == b'from far away' and t[0].via_mqtt, 'shown in the app, marked as from MQTT: %s' % t)
    check(not proxied(g), 'and not handed up again')
step('D', came_down)
step(down(0x14681, b'other channel', chan='Elsewhere')); step('D', lambda g: check(not texts_in(g), 'a channel not on here: not taken'))
step(down(0x14682, b'my own', gate='!%08x' % ME)); step('D', lambda g: check(not texts_in(g), 'what this gateway handed up: not taken'))
step('N 9000'); step('O', lambda g: check(not [d for h, d in outs141(g) if d.payload == b'from far away'], 'nothing from the internet goes on the air'))
set_ok(0x1468E, 'MQTT, the usual root', set_module_config=Mod(mqtt=Mod.MQTTConfig(**dict(MQ, root='msh'))))
get(0x1468F, 'the usual root carries the region', lambda a: a.get_module_config_response.mqtt.root == 'msh/US', get_module_config_request=admin_pb2.AdminMessage.MQTT_CONFIG)
set_ok(0x14690, 'MQTT off', set_module_config=Mod(mqtt=Mod.MQTTConfig(proxy_to_client_enabled=True, encryption_enabled=True)))
set_ok(0x14691, 'channel 0 as before', set_channel=lf())
set_ok(0x14692, 'neighbour info off', set_module_config=Mod(neighbor_info=Mod.NeighborInfoConfig()))
# --- what the app's user and other nodes notice, each with Meshtastic's classes on both ends
CN = 0x0c0c0c0c                                       # a contact, scanned as a QR code
set_ok(0x146A0, 'a contact added', add_contact=admin_pb2.SharedContact(node_num=CN, user=mesh_pb2.User(id='!0c0c0c0c', long_name='Contact', short_name='CO', public_key=bytes(range(100, 132)))))
step(T(mesh_pb2.ToRadio(want_config_id=69421)))
def contact(g):
    n = node_of(g, CN)
    check(n is not None and n.is_favorite and n.user.long_name == 'Contact', 'a contact is listed, a favourite: %s' % (n,))
step('D', contact)
set_ok(0x146A1, '"do not write to me" on', set_owner=mesh_pb2.User(is_unmessagable=True))
get(0x146A2, 'and read back', lambda a: a.get_owner_response.is_unmessagable, get_owner_request=True)
step('N 6000')
def card_says(want):
    def f(g):
        u = [mesh_pb2.User.FromString(d.payload) for h, d in outs141(g) if d.portnum == portnums_pb2.NODEINFO_APP and h['to'] == BC]
        check(len(u) >= 1 and u[0].is_unmessagable == want, 'the name card on the air says so: %s' % u)
    return f
step('O', card_says(True))
set_ok(0x146A3, 'and off', set_owner=mesh_pb2.User(is_unmessagable=False)); step('N 6000'); step('O', card_says(False))
# the same packet from the app twice: once on the air
twice = mesh_pb2.MeshPacket(to=BC, id=0x146B0, decoded=mesh_pb2.Data(portnum=portnums_pb2.TEXT_MESSAGE_APP, payload=b'once please'))
step(T(mesh_pb2.ToRadio(packet=twice))); step(T(mesh_pb2.ToRadio(packet=twice))); step('D')
texts146 = []
def collect(g): texts146.extend(h['id'] for h, d in outs141(g) if d.payload == b'once please')
step('N 5000'); step('O', collect); step('N 9000'); step('O', collect); step('N 60000')
step('O', lambda g: (collect(g), check(len(set(texts146)) == 1, 'a packet sent twice by the app is one packet: %s' % texts146)))
# asked for something this device does not have: "no response", naming the request
AN = 0x0a0a0a0a
step('A ' + air(ME, AN, 0x146C0, mesh_pb2.Data(portnum=portnums_pb2.STORE_FORWARD_APP, payload=b'\x08\x01', want_response=True)).hex()); step('D'); step('N 3000')
def refusal(rid, err, what):
    def f(g):
        r = [d for h, d in outs141(g) if h['to'] == AN and d.portnum == portnums_pb2.ROUTING_APP and d.request_id == rid]
        check(len(r) == 1 and mesh_pb2.Routing.FromString(r[0].payload).error_reason == err, '%s: %s' % (what, r))
    return f
step('O', refusal(0x146C0, mesh_pb2.Routing.NO_RESPONSE, 'a module not here: no response'))
# a bell: the app gets the text as it came
step(bc_air(AN, 0x146C1, mesh_pb2.Data(portnum=portnums_pb2.TEXT_MESSAGE_APP, payload=b'ring \x07')))
step('D', lambda g: check([p.decoded.payload for p in texts_in(g)] == [b'ring \x07'], 'a bell reaches the app'))
exec(open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'session1471.py')).read())   # (1.47.1) confirmations while the phone was away
