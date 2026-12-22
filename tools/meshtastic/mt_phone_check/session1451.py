# (1.45.1) The protocol level reported to the app (2.7.26: the Meshtastic release NightGlass is checked against), and
# what the apps switch on for firmware from 2.7.18: the coding rate above the preset's (refused here: only the preset's
# own is used). Every firmware-update admin message stays refused (session141.py generates them all from Meshtastic's
# own definition). Run from session145.py (exec'd: it shares its helpers).
import re
def fw_version(a):
    v = a.get_device_metadata_response.firmware_version
    m = re.search(r'(\d{1,2})\.(\d{1,2})\.(\d{1,2})', v)           # as the Android app reads it (DeviceVersion.kt)
    parts = v.split('.')
    return (v.startswith('2.7.26.ns') and m is not None and m.groups() == ('2', '7', '26')
            and [int(x) for x in parts[:3]] == [2, 7, 26])           # and as a split on '.' reads it (the iOS app)
get(0x14510, 'metadata: firmware 2.7.26.ns (the level it is checked against)', fw_version, get_device_metadata_request=True)
refused(0x14511, 'lora: coding rate 4/8 above the preset\'s (2.7.18 on raises it; not here)',
        set_config=Cfg(lora=Lora(hop_limit=5, config_ok_to_mqtt=True, coding_rate=8, **LF)))
set_ok(0x14512, 'lora: coding rate 4/5, the preset\'s own', set_config=Cfg(lora=Lora(hop_limit=5, config_ok_to_mqtt=True, coding_rate=5, **LF)))
set_ok(0x14513, 'lora: coding rate not set', set_config=Cfg(lora=Lora(hop_limit=5, config_ok_to_mqtt=True, **LF)))
refused(0x14514, 'reboot_ota_seconds (a firmware update)', err=mesh_pb2.Routing.NOT_AUTHORIZED, reboot_ota_seconds=5)
# (ota_request and enter_dfu_mode_request: refused NOT_AUTHORIZED in session141.py's generated list)
# each heartbeat answered with the queue status (the iOS app drops the link after 5 s without an answer, from 2.7.4)
hbk = dict(nonce=197330) if 'nonce' in mesh_pb2.Heartbeat.DESCRIPTOR.fields_by_name else {}
step(T(mesh_pb2.ToRadio(heartbeat=mesh_pb2.Heartbeat(**hbk))), res('R 5', 'heartbeat'))
step('D', lambda g: check(len([x for x in fr(g) if x.WhichOneof('payload_variant') == 'queueStatus']) == 1, 'heartbeat answered with the queue status'))
get(0x14516, 'metadata: the status message module excluded (2.7.20 on)',
    lambda a: a.get_device_metadata_response.excluded_modules & 0x8000 == 0x8000, get_device_metadata_request=True)
exec(open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'session1452.py')).read())   # (1.45.2) relayed, late acks, refusals
