# (1.41) Settings from the app, traceroute and position answers, the app's device figures, reactions and replies, and the
# node list and messages kept across a restart. Run from session.py (exec'd: it shares its helpers); each step is a
# (line for the harness, check of what came back) pair, so the checks follow the script without counting by hand.
from meshtastic import telemetry_pb2, module_config_pb2
Cfg, Lora = config_pb2.Config, config_pb2.Config.LoRaConfig
TN = 0x22334455                                       # a node heard in this part: "Trail Head"
ZPUB = rawpub(X25519PrivateKey.from_private_bytes(bytes(range(60, 92))))
steps141 = []
def outs141(got):                                        # (frames sent privately here cannot be opened with the channel key: left out)
    r = []
    for g in got:
        if not g.startswith('O '): continue
        b = bytes.fromhex(g[2:])
        if b[13] == 0: continue
        try: r.append(unair(b))
        except Exception: pass
    return r
def step(line, fn=None): steps141.append((line, fn))
def adm(pid, **kw): return admin_pkt(pid, admin_pb2.AdminMessage(**kw))
def res(want, what):
    def f(g): check(g == [want], '%s: %s' % (what, g))
    return f
def answered(rid, what, test=None, err=mesh_pb2.Routing.NONE):
    def f(g):
        fs = fr(g)
        check(routing_for(fs, rid) == [err], '%s: routing %s' % (what, routing_for(fs, rid)))
        if test:
            a = admin_answers(fs, rid)
            check(len(a) == 1 and len(a[0].session_passkey) == 8 and test(a[0]), '%s: %s' % (what, a[0] if a else 'no answer'))
            if a: passkeys.append(a[0].session_passkey)
    return f
passkeys = []
def set_ok(pid, what, kind='R 10', **kw):
    step(adm(pid, **kw), res(kind, what)); step('D', answered(pid, what))
def refused(pid, what, err=mesh_pb2.Routing.BAD_REQUEST, **kw):
    step(adm(pid, **kw), res('R 12', what)); step('D', answered(pid, what, err=err))
def get(pid, what, test, **kw):
    step(adm(pid, **kw), res('R 11', what)); step('D', answered(pid, what, test))

# --- reading settings, as the app does when a settings page opens
get(0xF01, 'get_owner', lambda a: a.get_owner_response.long_name == 'Taken Over' and a.get_owner_response.short_name == 'RF'
    and a.get_owner_response.hw_model == mesh_pb2.M5STACK_CARDPUTER_ADV, get_owner_request=True)
get(0xF02, 'get_config lora', lambda a: a.get_config_response.lora.region == Lora.US and a.get_config_response.lora.use_preset
    and a.get_config_response.lora.modem_preset == Lora.LONG_FAST and a.get_config_response.lora.hop_limit == 3,
    get_config_request=admin_pb2.AdminMessage.LORA_CONFIG)
get(0xF03, 'get_channel 0', lambda a: a.get_channel_response.index == 0 and a.get_channel_response.role == channel_pb2.Channel.PRIMARY,
    get_channel_request=1)
get(0xF04, 'get_device_metadata', lambda a: a.get_device_metadata_response.hw_model == mesh_pb2.M5STACK_CARDPUTER_ADV
    and a.get_device_metadata_response.firmware_version.startswith('2.'), get_device_metadata_request=True)
get(0xF05, 'get_module_config mqtt (off: empty)', lambda a: a.get_module_config_response.WhichOneof('payload_variant') == 'mqtt'
    and not a.get_module_config_response.mqtt.enabled, get_module_config_request=admin_pb2.AdminMessage.MQTT_CONFIG)
refused(0xF06, 'get_channel 9 (there are 8)', get_channel_request=9)
step('N 0', lambda g: check(len(passkeys) == 5 and len(set(passkeys)) == 1, 'one session passkey across the answers (kept 150 s)'))

# --- the owner
set_ok(0xF10, 'set_owner Ridge Walker / RW', set_owner=mesh_pb2.User(long_name='Ridge Walker', short_name='RW'))
def nodeinfo_out(g):
    u = [mesh_pb2.User.FromString(d.payload) for h, d in outs141(g) if d.portnum == portnums_pb2.NODEINFO_APP and h['to'] == BC]
    check(len(u) >= 1 and u[0].long_name == 'Ridge Walker' and u[0].short_name == 'RW' and u[0].hw_model == mesh_pb2.M5STACK_CARDPUTER_ADV,
          'the new name card goes out: %s' % u)
step('N 6000'); step('O', nodeinfo_out)
refused(0xF11, 'set_owner with an emoji', set_owner=mesh_pb2.User(long_name='Café ☕', short_name='CF'))
refused(0xF12, 'set_owner licensed', set_owner=mesh_pb2.User(long_name='K0ABC', short_name='K0', is_licensed=True))
refused(0xF13, 'set_owner short name of 5', set_owner=mesh_pb2.User(long_name='Five', short_name='FIVES'))

# --- device, position, LoRa, Bluetooth, security, modules, channels
set_ok(0xF20, 'device: CLIENT_MUTE, name card every 2 h', set_config=Cfg(device=Cfg.DeviceConfig(role=Cfg.DeviceConfig.CLIENT_MUTE, node_info_broadcast_secs=7200)))
refused(0xF21, 'device: role CLIENT from the app (set on the Cardputer, 1.44)', set_config=Cfg(device=Cfg.DeviceConfig(role=Cfg.DeviceConfig.CLIENT)))
refused(0xF22, 'device: name card every 10 min', set_config=Cfg(device=Cfg.DeviceConfig(role=Cfg.DeviceConfig.CLIENT_MUTE, node_info_broadcast_secs=600)))
get(0xF23, 'get_config device', lambda a: a.get_config_response.device.role == Cfg.DeviceConfig.CLIENT_MUTE
    and a.get_config_response.device.node_info_broadcast_secs == 7200, get_config_request=admin_pb2.AdminMessage.DEVICE_CONFIG)
LF = dict(use_preset=True, modem_preset=Lora.LONG_FAST, region=Lora.US, tx_enabled=True, tx_power=22)
set_ok(0xF30, 'lora: hop limit 5, OK to MQTT', set_config=Cfg(lora=Lora(hop_limit=5, config_ok_to_mqtt=True, **LF)))
get(0xF31, 'get_config lora after', lambda a: a.get_config_response.lora.hop_limit == 5 and a.get_config_response.lora.config_ok_to_mqtt,
    get_config_request=admin_pb2.AdminMessage.LORA_CONFIG)
def five_hops(g):
    t = [(h, d) for h, d in outs141(g) if d.portnum == portnums_pb2.TEXT_MESSAGE_APP and d.payload == b'five hops']
    check(len(t) == 1 and t[0][0]['hop'] == 5 and t[0][0]['start'] == 5 and t[0][1].bitfield & 1 == 1,
          'a text goes out with 5 hops and the OK-to-MQTT bit: %s' % [(h, d.bitfield) for h, d in t])
step('S five hops'); step('N 3000'); step('O', five_hops)
# (1.42) a preset and a slot are taken from the app (the caller retunes); the region never is
set_ok(0xF33, 'lora: MEDIUM_FAST (1.42)', set_config=Cfg(lora=Lora(hop_limit=5, config_ok_to_mqtt=True, **dict(LF, modem_preset=Lora.MEDIUM_FAST))))
get(0xF3B, 'get_config lora: MEDIUM_FAST as taken', lambda a: a.get_config_response.lora.modem_preset == Lora.MEDIUM_FAST
    and a.get_config_response.lora.region == Lora.US, get_config_request=admin_pb2.AdminMessage.LORA_CONFIG)
set_ok(0xF34, 'lora: slot 5 (1.42)', set_config=Cfg(lora=Lora(hop_limit=5, config_ok_to_mqtt=True, **dict(LF, channel_num=5))))
get(0xF3C, 'get_config lora: LongFast, slot 5', lambda a: a.get_config_response.lora.modem_preset == Lora.LONG_FAST
    and a.get_config_response.lora.channel_num == 5, get_config_request=admin_pb2.AdminMessage.LORA_CONFIG)
set_ok(0xF3D, 'lora: back to LongFast, slot from the name', set_config=Cfg(lora=Lora(hop_limit=5, config_ok_to_mqtt=True, **LF)))
for pid, what, kw in ((0xF32, 'lora: region EU_868', dict(LF, region=Lora.EU_868)), (0xF39, 'lora: slot 105 (past the US band)', dict(LF, channel_num=105)),
                      (0xF3A, 'lora: LONG_SLOW (deprecated)', dict(LF, modem_preset=Lora.LONG_SLOW)), (0xF35, 'lora: sending off', dict(LF, tx_enabled=False)),
                      (0xF36, 'lora: no preset', dict(LF, use_preset=False)), (0xF37, 'lora: hop limit 9', dict(LF, hop_limit=9)),
                      (0xF38, 'lora: a frequency of its own', dict(LF, override_frequency=915.0))):
    refused(pid, what, set_config=Cfg(lora=Lora(**kw)))
refused(0xF40, 'position every minute', set_config=Cfg(position=Cfg.PositionConfig(position_broadcast_secs=60)))
set_ok(0xF41, 'position every 15 min', set_config=Cfg(position=Cfg.PositionConfig(position_broadcast_secs=900)))
get(0xF42, 'get_config position', lambda a: a.get_config_response.position.position_broadcast_secs == 900,
    get_config_request=admin_pb2.AdminMessage.POSITION_CONFIG)
set_ok(0xF43, 'bluetooth on, random PIN', kind='R 11', set_config=Cfg(bluetooth=Cfg.BluetoothConfig(enabled=True, mode=Cfg.BluetoothConfig.RANDOM_PIN)))
set_ok(0xF44, 'bluetooth fixed PIN (1.46: taken)', set_config=Cfg(bluetooth=Cfg.BluetoothConfig(enabled=True, mode=Cfg.BluetoothConfig.FIXED_PIN, fixed_pin=123456)))
refused(0xF45, 'security with an admin key', set_config=Cfg(security=Cfg.SecurityConfig(private_key=NEWPRIV, admin_key=[b'k' * 32])))
refused(0xF46, 'security managed', set_config=Cfg(security=Cfg.SecurityConfig(private_key=NEWPRIV, is_managed=True)))
set_ok(0xF47, 'display section, empty: metric (1.46)', kind='R 10', set_config=Cfg(display=Cfg.DisplayConfig()))
set_ok(0xF48, 'power saving on (taken without effect, as a node without the hardware)', kind='R 11', set_config=Cfg(power=Cfg.PowerConfig(is_power_saving=True)))
# whole sections as the apps send them back (every field as read, plus the user's change): saved, not refused
set_ok(0xF4C, 'whole device section', set_config=Cfg(device=Cfg.DeviceConfig(role=Cfg.DeviceConfig.CLIENT_MUTE, rebroadcast_mode=Cfg.DeviceConfig.LOCAL_ONLY,
       node_info_broadcast_secs=7200, double_tap_as_button_press=True, disable_triple_click=True, tzdef='MST7MDT,M3.2.0,M11.1.0', led_heartbeat_disabled=True)))
set_ok(0xF4D, 'whole position section', set_config=Cfg(position=Cfg.PositionConfig(position_broadcast_secs=900, position_broadcast_smart_enabled=True,
       gps_update_interval=120, position_flags=811, broadcast_smart_minimum_distance=100, broadcast_smart_minimum_interval_secs=30,
       gps_mode=Cfg.PositionConfig.ENABLED)))
set_ok(0xF4E, 'whole bluetooth section (a fixed PIN with random mode): a random one again', kind='R 10', set_config=Cfg(bluetooth=Cfg.BluetoothConfig(enabled=True,
       mode=Cfg.BluetoothConfig.RANDOM_PIN, fixed_pin=123456)))
refused(0xF4F, 'bluetooth off', set_config=Cfg(bluetooth=Cfg.BluetoothConfig(enabled=False)))
refused(0xF49, 'MQTT module on', set_module_config=module_config_pb2.ModuleConfig(mqtt=module_config_pb2.ModuleConfig.MQTTConfig(enabled=True)))
set_ok(0xF4A, 'MQTT module left off', kind='R 11', set_module_config=module_config_pb2.ModuleConfig(mqtt=module_config_pb2.ModuleConfig.MQTTConfig()))
# (1.43) the telemetry page: what this device sends (off by default, every hour); saved as it is: taken; changed: refused
get(0xF70, 'get_module_config telemetry (sending off, 3600 s)', lambda a: a.get_module_config_response.WhichOneof('payload_variant') == 'telemetry'
    and not a.get_module_config_response.telemetry.device_telemetry_enabled
    and not a.get_module_config_response.telemetry.environment_measurement_enabled
    and a.get_module_config_response.telemetry.device_update_interval == 3600, get_module_config_request=admin_pb2.AdminMessage.TELEMETRY_CONFIG)
set_ok(0xF71, 'telemetry page saved unchanged', kind='R 11', set_module_config=module_config_pb2.ModuleConfig(telemetry=module_config_pb2.ModuleConfig.TelemetryConfig(
    device_update_interval=3600, environment_update_interval=3600)))
refused(0xF72, 'device telemetry switched on from the app', set_module_config=module_config_pb2.ModuleConfig(telemetry=module_config_pb2.ModuleConfig.TelemetryConfig(
    device_telemetry_enabled=True, device_update_interval=3600)))
refused(0xF73, 'telemetry interval changed from the app', set_module_config=module_config_pb2.ModuleConfig(telemetry=module_config_pb2.ModuleConfig.TelemetryConfig(
    device_update_interval=900)))
refused(0xF74, 'air quality switched on (another module)', set_module_config=module_config_pb2.ModuleConfig(telemetry=module_config_pb2.ModuleConfig.TelemetryConfig(
    air_quality_enabled=True)))
# (1.43) a waypoint from the app goes out as the app wrote it (the device keeps it too), then the app's delete
# (expire = 1); a waypoint and telemetry heard on the air reach the app unchanged
WP = mesh_pb2.Waypoint(id=0x99, latitude_i=400153000, longitude_i=-1052705000, expire=0x7fffffff, name='Camp', description='by the lake',
                       icon=0x1F3D5)
WPD = mesh_pb2.Waypoint(); WPD.CopyFrom(WP); WPD.expire = 1
def wp_out(want, what):
    def f(g):
        ws = [mesh_pb2.Waypoint.FromString(d.payload) for h, d in outs141(g) if d.portnum == portnums_pb2.WAYPOINT_APP]
        check(ws == [want], '%s: %s' % (what, ws))
    return f
def app_got(port, want, what):
    def f(g):
        ps = [x.packet.decoded.payload for x in fr(g) if x.WhichOneof('payload_variant') == 'packet' and x.packet.decoded.portnum == port]
        check(ps == [want.SerializeToString()], '%s: %d packet(s)' % (what, len(ps)))
    return f
for pid, w, what in ((0xF75, WP, 'a waypoint'), (0xF76, WPD, 'its delete')):
    step(T(mesh_pb2.ToRadio(packet=mesh_pb2.MeshPacket(to=BC, id=pid, decoded=mesh_pb2.Data(portnum=portnums_pb2.WAYPOINT_APP,
         payload=w.SerializeToString())))), res('R 2', 'the app sends %s' % what))
    step('O', wp_out(w, '%s on the air, as the app wrote it' % what))
WP2 = mesh_pb2.Waypoint(id=0x9A, latitude_i=-337000000, longitude_i=1512000000, locked_to=TN, name='Cache', icon=0x1F4E6)
step('A ' + air(BC, TN, 0xF77, mesh_pb2.Data(portnum=portnums_pb2.WAYPOINT_APP, payload=WP2.SerializeToString())).hex(), res('X 9', 'a waypoint heard (MTR_WAYPOINT)'))
step('D', app_got(portnums_pb2.WAYPOINT_APP, WP2, 'the heard waypoint reaches the app unchanged'))
TL = telemetry_pb2.Telemetry(time=1797570000, environment_metrics=telemetry_pb2.EnvironmentMetrics(temperature=-3.5, relative_humidity=81.0))
step('A ' + air(BC, TN, 0xF78, mesh_pb2.Data(portnum=portnums_pb2.TELEMETRY_APP, payload=TL.SerializeToString())).hex(), res('X 8', 'telemetry heard (MTR_TELEMETRY)'))
step('D', app_got(portnums_pb2.TELEMETRY_APP, TL, 'the heard telemetry reaches the app unchanged'))
# (1.44) role CLIENT, switched on on the Cardputer: the app is told the true role; the Device page saved as it is, is taken,
# a change refused; a broadcast heard goes out again as Meshtastic's classes read it: the same packet, one hop fewer, this
# device as the relay. Then off again: CLIENT_MUTE, and a change to CLIENT refused as before.
step('L 1', res('L 1', 'role CLIENT on (on the Cardputer)'))
get(0xF79, 'get_config device: CLIENT, rebroadcast LOCAL_ONLY', lambda a: a.get_config_response.device.role == Cfg.DeviceConfig.CLIENT
    and a.get_config_response.device.rebroadcast_mode == Cfg.DeviceConfig.LOCAL_ONLY, get_config_request=admin_pb2.AdminMessage.DEVICE_CONFIG)
get(0xF7A, 'get_device_metadata: role CLIENT', lambda a: a.get_device_metadata_response.role == Cfg.DeviceConfig.CLIENT, get_device_metadata_request=True)
set_ok(0xF7B, 'device page saved unchanged (CLIENT, LOCAL_ONLY)', set_config=Cfg(device=Cfg.DeviceConfig(role=Cfg.DeviceConfig.CLIENT,
       rebroadcast_mode=Cfg.DeviceConfig.LOCAL_ONLY, node_info_broadcast_secs=7200)))
refused(0xF7C, 'device: CLIENT_MUTE from the app (set on the Cardputer)', set_config=Cfg(device=Cfg.DeviceConfig(role=Cfg.DeviceConfig.CLIENT_MUTE,
        node_info_broadcast_secs=7200)))
refused(0xF7D, 'device: rebroadcast ALL from the app', set_config=Cfg(device=Cfg.DeviceConfig(role=Cfg.DeviceConfig.CLIENT, node_info_broadcast_secs=7200)))
RELAYED = mesh_pb2.Data(portnum=portnums_pb2.TEXT_MESSAGE_APP, payload=b'pass this on')
for _ in range(4): step('N 30000'); step('O')              # (1.46) what still waits goes first: a relay held over 10 s is dropped
step('A ' + air(BC, TN, 0xF7E, RELAYED).hex(), res('X 3', 'a broadcast heard (3 hops left)'))
step('N 8000')
def relayed(g):
    rs = [(h, d) for h, d in outs141(g) if h['frm'] == TN and h['id'] == 0xF7E]
    check(len(rs) == 1 and rs[0][0]['hop'] == 2 and rs[0][0]['start'] == 3 and rs[0][0]['relay'] == (ME & 0xff) and rs[0][0]['to'] == BC
          and rs[0][1] == RELAYED, 'passed on as Meshtastic reads it: %s' % [(h, str(d)) for h, d in rs])
step('O', relayed)
step('L 0', res('L 0', 'role CLIENT off'))
refused(0xF7F, 'device: CLIENT from the app while off', set_config=Cfg(device=Cfg.DeviceConfig(role=Cfg.DeviceConfig.CLIENT,
        rebroadcast_mode=Cfg.DeviceConfig.LOCAL_ONLY)))
# (1.42) channels from the app: a secondary with its own AES-256 key taken and read back; bad ones refused
refused(0xF4B, 'set_channel: a secondary without a name', set_channel=channel_pb2.Channel(index=1, role=channel_pb2.Channel.SECONDARY))
TRAILKEY = bytes(range(64, 96))
set_ok(0xF53, 'set_channel: Trail, AES-256, channel 2', set_channel=channel_pb2.Channel(index=2, role=channel_pb2.Channel.SECONDARY,
       settings=channel_pb2.ChannelSettings(name='Trail', psk=TRAILKEY)))
get(0xF54, 'get_channel 2 after', lambda a: a.get_channel_response.index == 2 and a.get_channel_response.role == channel_pb2.Channel.SECONDARY
    and a.get_channel_response.settings.name == 'Trail' and a.get_channel_response.settings.psk == TRAILKEY, get_channel_request=3)
# (1.42) the keys of channels 2-4 as Meshtastic uses them, checked with the reference AES (Python's cryptography),
# both ways: AES-256 (Trail), AES-128 (Camp), the default key moved up by 3 (psk 0x04, "Def3")
CAMPKEY = bytes(range(100, 116))
DEF3KEY = KEY[:15] + bytes([KEY[15] + 3])
def ctrk(key, frm, pid, b):
    nonce = struct.pack('<I', pid) + b'\0'*4 + struct.pack('<I', frm) + b'\0'*4
    e = Cipher(algorithms.AES(key), modes.CTR(nonce)).encryptor(); return e.update(b) + e.finalize()
def chash(name, key):
    h = 0
    for b in name.encode() + key: h ^= b
    return h
def airk(name, key, to, frm, pid, data):
    return struct.pack('<IIIBBBB', to, frm, pid, 3 | (3 << 5), chash(name, key), 0, 0x55) + ctrk(key, frm, pid, data.SerializeToString())
set_ok(0xF5B, 'set_channel: Camp, AES-128, channel 3', set_channel=channel_pb2.Channel(index=3, role=channel_pb2.Channel.SECONDARY,
       settings=channel_pb2.ChannelSettings(name='Camp', psk=CAMPKEY)))
set_ok(0xF5C, 'set_channel: Def3, the default key + 3, channel 4', set_channel=channel_pb2.Channel(index=4, role=channel_pb2.Channel.SECONDARY,
       settings=channel_pb2.ChannelSettings(name='Def3', psk=b'\x04')))
for idx, name, key, pid in ((2, 'Trail', TRAILKEY, 0xF5D), (3, 'Camp', CAMPKEY, 0xF5E), (4, 'Def3', DEF3KEY, 0xF5F)):
    text = ('on %s' % name).encode()
    step(T(mesh_pb2.ToRadio(packet=mesh_pb2.MeshPacket(to=BC, id=pid, channel=idx, decoded=mesh_pb2.Data(portnum=portnums_pb2.TEXT_MESSAGE_APP, payload=text)))),
         res('R 2', 'the app sends on %s' % name))
    def sent_on(g, name=name, key=key, pid=pid, text=text):
        ok = False
        for l in g:
            if not l.startswith('O '): continue
            b = bytes.fromhex(l[2:])
            to, frm, ipid, flags, h, nh, relay = struct.unpack('<IIIBBBB', b[:16])
            if ipid != pid: continue
            d = mesh_pb2.Data.FromString(ctrk(key, frm, ipid, b[16:]))
            ok = h == chash(name, key) and d.payload == text and frm == ME
        check(ok, 'on the air on %s: its hash, opened by the reference AES with its key' % name)
    step('N 3000'); step('O', sent_on)
    heard = ('heard on %s' % name).encode()
    step('A ' + airk(name, key, BC, TN, pid + 0x100, mesh_pb2.Data(portnum=portnums_pb2.TEXT_MESSAGE_APP, payload=heard)).hex(),
         res('X 3', 'a frame sealed by the reference AES on %s: read as a text' % name))
    def to_app(g, idx=idx, heard=heard, name=name):
        p = [x.packet for x in fr(g) if x.WhichOneof('payload_variant') == 'packet' and x.packet.decoded.payload == heard]
        check(len(p) == 1 and p[0].channel == idx, 'given to the app on channel %d (%s): %s' % (idx, name, [x.channel for x in p]))
    step('D', to_app)
set_ok(0xF60, 'set_channel: channel 3 off', set_channel=channel_pb2.Channel(index=3, role=channel_pb2.Channel.DISABLED))
set_ok(0xF61, 'set_channel: channel 4 off', set_channel=channel_pb2.Channel(index=4, role=channel_pb2.Channel.DISABLED))
refused(0xF55, 'set_channel: a primary at index 3', set_channel=channel_pb2.Channel(index=3, role=channel_pb2.Channel.PRIMARY,
        settings=channel_pb2.ChannelSettings(name='Main', psk=b'\x01')))
refused(0xF56, 'set_channel: a 20-byte key', set_channel=channel_pb2.Channel(index=3, role=channel_pb2.Channel.SECONDARY,
        settings=channel_pb2.ChannelSettings(name='Odd', psk=b'k' * 20)))
refused(0xF57, 'set_channel: a name with a comma', set_channel=channel_pb2.Channel(index=3, role=channel_pb2.Channel.SECONDARY,
        settings=channel_pb2.ChannelSettings(name='a,b', psk=b'\x01')))
set_ok(0xF58, 'set_channel: channel 2 switched off', set_channel=channel_pb2.Channel(index=2, role=channel_pb2.Channel.DISABLED))
get(0xF59, 'get_channel 2 off again', lambda a: a.get_channel_response.index == 2 and a.get_channel_response.role == channel_pb2.Channel.DISABLED,
    get_channel_request=3)
set_ok(0xF50, 'begin_edit_settings', kind='R 11', begin_edit_settings=True)
set_ok(0xF51, 'set_time_only', kind='R 11', set_time_only=1797570000)
set_ok(0xF52, 'commit_edit_settings', kind='R 11', commit_edit_settings=True)

# --- every other admin message, generated from Meshtastic's own definition: refused, the firmware ones NOT_AUTHORIZED
TAKEN = {'get_channel_request', 'get_owner_request', 'get_config_request', 'get_module_config_request', 'get_device_metadata_request',
         'set_owner', 'set_channel', 'set_config', 'set_module_config', 'remove_by_nodenum', 'set_time_only', 'begin_edit_settings',
         'commit_edit_settings', 'add_contact', 'session_passkey',
         'set_favorite_node', 'remove_favorite_node', 'set_ignored_node', 'remove_ignored_node', 'toggle_muted_node',   # (1.46)
         'nodedb_reset', 'reboot_seconds', 'shutdown_seconds', 'set_fixed_position', 'remove_fixed_position',
         'get_device_connection_status_request', 'get_canned_message_module_messages_request', 'set_canned_message_module_messages'}
FIRMWARE = {'ota_request', 'enter_dfu_mode_request', 'reboot_ota_seconds', 'factory_reset_device',
            'factory_reset_config', 'exit_simulator', 'delete_file_request', 'backup_preferences', 'restore_preferences',
            'remove_backup_preferences'}
others = [f for f in admin_pb2.AdminMessage.DESCRIPTOR.fields if f.name not in TAKEN]
check(FIRMWARE - {'reboot_ota_seconds'} <= {f.name for f in others}, 'every firmware / system message is in the definition')
from google.protobuf.descriptor import FieldDescriptor as FD
pid = 0xF100
for f in others:
    a = admin_pb2.AdminMessage()
    if f.type == FD.TYPE_MESSAGE:
        getattr(a, f.name).SetInParent()
        if f.name == 'ota_request': a.ota_request.reboot_ota_mode = 1   # a firmware update asked for in earnest
    elif f.type == FD.TYPE_BOOL: setattr(a, f.name, True)
    elif f.type == FD.TYPE_STRING: setattr(a, f.name, 'x')
    elif f.type == FD.TYPE_BYTES: setattr(a, f.name, b'x')
    elif f.type == FD.TYPE_ENUM: setattr(a, f.name, f.enum_type.values[-1].number)
    else: setattr(a, f.name, 5)
    want = mesh_pb2.Routing.NOT_AUTHORIZED
    step(admin_pkt(pid, a), res('R 12', 'admin %s (%d) refused' % (f.name, f.number)))
    step('D', answered(pid, 'admin %s' % f.name, err=want))
    pid += 1
def no_change(g):
    f = fr(g)
    own = [x.node_info.user for x in f if x.WhichOneof('payload_variant') == 'node_info' and x.node_info.num == ME]
    sec = [x.config.security for x in f if x.WhichOneof('payload_variant') == 'config' and x.config.WhichOneof('payload_variant') == 'security']
    check(own and own[0].long_name == 'Ridge Walker' and sec and sec[0].private_key == NEWPRIV, 'after every refused one: name and key unchanged')
step(T(mesh_pb2.ToRadio(want_config_id=5050))); step('D', no_change)

# --- nodes: removed, added as a contact (from a shared card / QR code)
step('A ' + air(BC, TN, 0x4000, mesh_pb2.Data(portnum=portnums_pb2.NODEINFO_APP,
            payload=mesh_pb2.User(id='!22334455', long_name='Trail Head', short_name='TH', hw_model=43).SerializeToString())).hex())
step('D')
set_ok(0xF60, 'remove_by_nodenum Base Camp', remove_by_nodenum=X)
sc = admin_pb2.SharedContact(node_num=ZN, user=mesh_pb2.User(id='!0a0b0c0d', long_name='Zulu Point', short_name='ZP', public_key=ZPUB))
set_ok(0xF61, 'add_contact Zulu Point', add_contact=sc)
refused(0xF62, 'add_contact without a key', add_contact=admin_pb2.SharedContact(node_num=0x0c0c0c0c, user=mesh_pb2.User(long_name='No Key')))
def nodes_after(g):
    ns = {x.node_info.num: x.node_info for x in fr(g) if x.WhichOneof('payload_variant') == 'node_info'}
    check(X not in ns, 'Base Camp removed from the list')
    check(ZN in ns and ns[ZN].user.long_name == 'Zulu Point' and ns[ZN].user.public_key == ZPUB, 'Zulu Point listed, with its key')
    check(TN in ns and ns[TN].user.long_name == 'Trail Head', 'Trail Head listed')
step(T(mesh_pb2.ToRadio(want_config_id=69421))); step('D', nodes_after)

# --- traceroute: this device as the destination, then a reply to one the app sent
step('A ' + air(ME, TN, 0x4001, mesh_pb2.Data(portnum=portnums_pb2.TRACEROUTE_APP, payload=mesh_pb2.RouteDiscovery().SerializeToString(),
                                              want_response=True), hop=2, start=3).hex())
step('D'); step('N 6000')
def trace_answer(g):
    t = [(h, d) for h, d in outs141(g) if d.portnum == portnums_pb2.TRACEROUTE_APP and d.request_id == 0x4001]
    ok = False
    if len(t) == 1:
        h, d = t[0]
        r = mesh_pb2.RouteDiscovery.FromString(d.payload)
        ok = h['to'] == TN and list(r.route) == [0xFFFFFFFF] and list(r.snr_towards) == [-128, 26] and h['hop'] == 3 and h['start'] == 3
        print('traceroute answer:', list(r.route), list(r.snr_towards), 'hops', h['hop'])
    check(ok, 'traceroute answered as Meshtastic does: the unknown hop padded, own SNR (6.5 dB x 4) added, 1 hop used + 2')
step('O', trace_answer)
step('A ' + air(ME, TN, 0x4002, mesh_pb2.Data(portnum=portnums_pb2.TRACEROUTE_APP, request_id=0x7777,
            payload=mesh_pb2.RouteDiscovery(route=[0x33], snr_towards=[20, 24]).SerializeToString()), hop=1, start=3).hex())
def trace_back(g):
    p = [x.packet for x in fr(g) if x.WhichOneof('payload_variant') == 'packet' and x.packet.decoded.portnum == portnums_pb2.TRACEROUTE_APP
         and x.packet.decoded.request_id == 0x7777]
    r = mesh_pb2.RouteDiscovery.FromString(p[0].decoded.payload) if p else None
    check(r is not None and list(r.route) == [0x33] and list(r.route_back) == [0xFFFFFFFF, 0xFFFFFFFF] and list(r.snr_back) == [-128, -128, 26],
          'the app gets the route back with the 2 unknown hops and this device\'s SNR: %s' % r)
step('D', trace_back)

# --- a traceroute with want_ack: the answer is the acknowledgement (one frame back, not two), as ReliableRouter
step('A ' + air(ME, TN, 0x4005, mesh_pb2.Data(portnum=portnums_pb2.TRACEROUTE_APP, payload=mesh_pb2.RouteDiscovery().SerializeToString(),
                                              want_response=True), ack=True).hex())
step('D'); step('N 6000')
def one_frame(g):
    o = [(h, d) for h, d in outs141(g) if h['to'] == TN]
    check(len(o) == 1 and o[0][1].portnum == portnums_pb2.TRACEROUTE_APP and o[0][1].request_id == 0x4005,
          'a traceroute wanting an ack: only the answer goes back: %s' % [(d.portnum, d.request_id) for h, d in o])
step('O', one_frame)
# --- "wants a response" in the flags field (bit 1) only, as Meshtastic's router also reads it
step('A ' + air(ME, TN, 0x4006, mesh_pb2.Data(portnum=portnums_pb2.TRACEROUTE_APP, payload=mesh_pb2.RouteDiscovery().SerializeToString(),
                                              bitfield=2), hop=0, start=0).hex())
step('D'); step('N 6000')
def bit1(g):
    o = [(h, d) for h, d in outs141(g) if d.portnum == portnums_pb2.TRACEROUTE_APP and d.request_id == 0x4006]
    check(len(o) == 1 and o[0][0]['hop'] == 0 and o[0][1].bitfield & 2 == 0,
          'want_response in bit 1 answered; asked with 0 hops (flags present): answered with 0 hops: %s' % [(h['hop'], d.bitfield) for h, d in o])
step('O', bit1)

# --- "where are you": answered with the position while sharing is on, at most every 3 minutes
pos_req = lambda pid: 'A ' + air(ME, TN, pid, mesh_pb2.Data(portnum=portnums_pb2.POSITION_APP, want_response=True,
                                 payload=mesh_pb2.Position(latitude_i=401000000, longitude_i=-1052000000).SerializeToString())).hex()
step('P 1'); step('G'); step(pos_req(0x4003)); step('D'); step('N 6000')
def pos_answer(g):
    t = [(h, d) for h, d in outs141(g) if d.portnum == portnums_pb2.POSITION_APP and d.request_id == 0x4003]
    p = mesh_pb2.Position.FromString(t[0][1].payload) if t else None
    check(t and t[0][0]['to'] == TN and p.precision_bits == 13 and abs(p.latitude_i - 400153000) < 300000, 'position answered to the asker, rounded: %s' % p)
step('O', pos_answer)
step(pos_req(0x4004)); step('D'); step('N 6000')
step('O', lambda g: check(not [1 for h, d in outs141(g) if d.portnum == portnums_pb2.POSITION_APP and d.request_id == 0x4004],
                          'a second request within 3 minutes: not answered'))

# --- the app's device figures
def metrics(g):
    p = [x.packet for x in fr(g) if x.WhichOneof('payload_variant') == 'packet' and x.packet.decoded.portnum == portnums_pb2.TELEMETRY_APP]
    t = telemetry_pb2.Telemetry.FromString(p[0].decoded.payload) if p else None
    check(t is not None and getattr(p[0], 'from') == ME and t.device_metrics.battery_level == 77 and abs(t.device_metrics.voltage - 3.95) < 0.01
          and t.device_metrics.uptime_seconds == 3600 and t.device_metrics.channel_utilization >= 0, 'device metrics to the app: %s' % t)
def local(g):
    p = [x.packet for x in fr(g) if x.WhichOneof('payload_variant') == 'packet' and x.packet.decoded.portnum == portnums_pb2.TELEMETRY_APP]
    t = telemetry_pb2.Telemetry.FromString(p[0].decoded.payload) if p else None
    ls = t.local_stats if t else None
    check(ls is not None and ls.num_packets_tx > 0 and ls.num_total_nodes >= 2 and ls.heap_free_bytes == 150000 and ls.heap_total_bytes == 320000
          and ls.num_tx_relay == 1,   # (1.46) the one passed on in the relay step
          'local stats to the app: %s' % ls)
step('Y 0'); step('D', metrics); step('Y 1'); step('D', local)

# --- a reaction and a reply heard while the app was away: given to it as a reaction and a reply when it comes back
step(T(mesh_pb2.ToRadio(disconnect=True))); step('D')
step('A ' + air(BC, TN, 0x4010, mesh_pb2.Data(portnum=portnums_pb2.TEXT_MESSAGE_APP, payload='👋'.encode(), emoji=1, reply_id=0x55)).hex())
step('A ' + air(BC, TN, 0x4011, mesh_pb2.Data(portnum=portnums_pb2.TEXT_MESSAGE_APP, payload=b'on my way', reply_id=0x55)).hex())
def backlog(g):
    p = {x.packet.id: x.packet for x in fr(g) if x.WhichOneof('payload_variant') == 'packet' and x.packet.decoded.portnum == portnums_pb2.TEXT_MESSAGE_APP}
    r, t = p.get(0x4010), p.get(0x4011)
    check(r is not None and r.decoded.emoji == 1 and r.decoded.payload == '👋'.encode() and r.decoded.reply_id == 0x55, 'the reaction, as a reaction: %s' % r)
    check(t is not None and t.decoded.reply_id == 0x55 and t.decoded.payload == b'on my way' and t.decoded.emoji == 0, 'the reply, under its message')
step(T(mesh_pb2.ToRadio(want_config_id=5151))); step('D', backlog)

# --- a restart: the node list and the messages from the card
def restarted(g):
    q = [x for x in g if x.startswith('Q ')]
    w = q[0].split() if q else []
    check(len(w) == 5 and w[1] == w[3] and w[2] == w[4] and int(w[1]) >= 3 and int(w[2]) >= 5, 'every line written is read back: %s' % q)
step('Q', restarted)
def after_restart(g):
    f = fr(g)
    ns = {x.node_info.num: x.node_info for x in f if x.WhichOneof('payload_variant') == 'node_info'}
    check(TN in ns and ns[TN].user.long_name == 'Trail Head' and ns[TN].last_heard == 1797570000, 'Trail Head known again, with when it was heard')
    check(ZN in ns and ns[ZN].user.long_name == 'Zulu Point', 'Zulu Point known again')
    txt = [x.packet for x in f if x.WhichOneof('payload_variant') == 'packet' and x.packet.decoded.portnum == portnums_pb2.TEXT_MESSAGE_APP]
    check(txt == [], 'messages the app had already: not given again (%d)' % len(txt))
step(T(mesh_pb2.ToRadio(want_config_id=5252))); step('D', after_restart)
exec(open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'session145.py')).read())   # (1.45) signing
script += [l for l, _ in steps141]

def run141(S):
    for l, fn in steps141:
        _, g = next(S)
        if fn: fn(g)
