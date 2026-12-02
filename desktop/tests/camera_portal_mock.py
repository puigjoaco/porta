#!/usr/bin/python3
"""Private-bus camera portal double. Never connects to the desktop's bus/devices."""
import os
from pathlib import Path
import socket
import sys

import dbus
import dbus.service
from dbus.mainloop.glib import DBusGMainLoop
from gi.repository import GLib

root = Path(os.environ["PORTA_CAMERA_PRIVATE_ROOT"])
assert (root / "synthetic-only").is_file()
assert os.environ["PIPEWIRE_RUNTIME_DIR"] == str(root / "runtime")
assert os.environ["XDG_RUNTIME_DIR"] == str(root / "runtime")
DBusGMainLoop(set_as_default=True)
bus = dbus.SessionBus()
SERVICE = "org.freedesktop.portal.Desktop"
PATH = "/org/freedesktop/portal/desktop"


class Request(dbus.service.Object):
    def __init__(self, portal, path):
        super().__init__(bus, path)
        self.portal = portal
        self.closed = False

    @dbus.service.signal("org.freedesktop.portal.Request", signature="ua{sv}")
    def Response(self, code, results):
        pass

    @dbus.service.method("org.freedesktop.portal.Request")
    def Close(self):
        self.closed = True
        self.portal.closed += 1


class Portal(dbus.service.Object):
    def __init__(self):
        self.name = dbus.service.BusName(SERVICE, bus)
        super().__init__(bus, PATH)
        self.mode = "allow"
        self.requests = []
        self.opened = self.closed = self.authorized = self.remote_calls = 0

    @dbus.service.method("org.porta.CameraTest", in_signature="s")
    def SetMode(self, mode):
        self.mode = str(mode)
        self.opened = self.closed = self.authorized = self.remote_calls = 0

    @dbus.service.method("org.porta.CameraTest", out_signature="a{su}")
    def Stats(self):
        return {"opened": self.opened, "closed": self.closed, "authorized": self.authorized, "remote_calls": self.remote_calls}

    @dbus.service.method("org.freedesktop.portal.Camera", in_signature="a{sv}", out_signature="o", sender_keyword="sender")
    def AccessCamera(self, options, sender):
        self.authorized += 1
        path = PATH + "/request/" + sender[1:].replace(".", "_") + "/" + str(options["handle_token"])
        request = Request(self, path)
        self.requests.append(request)
        if self.mode != "cancel":
            code = 1 if self.mode == "deny" else 2 if self.mode == "dismiss" else 0
            GLib.timeout_add(30, lambda: request.Response(code, {}) if not request.closed else None)
        return dbus.ObjectPath(path)

    @dbus.service.method("org.freedesktop.portal.Camera", in_signature="a{sv}", out_signature="h")
    def OpenPipeWireRemote(self, options):
        assert self.mode not in ("deny", "dismiss", "cancel")
        self.remote_calls += 1
        if self.mode == "remote-denied":
            raise dbus.DBusException("Camera access denied", name="org.freedesktop.portal.Error.NotAllowed")
        if self.mode == "remote-error" or (self.mode == "reopen-error" and self.remote_calls in (2, 3)):
            raise dbus.DBusException("Camera unavailable", name="org.freedesktop.portal.Error.Failed")
        self.opened += 1
        remote = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        remote.connect(str(root / "runtime/pipewire-0"))
        descriptor = dbus.types.UnixFd(remote.fileno())
        if self.mode == "revoke" or (self.mode == "reopen-error" and self.remote_calls == 1):
            def revoke():
                remote.shutdown(socket.SHUT_RDWR)
                remote.close()
                return False
            GLib.timeout_add(900, revoke)
        else:
            remote.close()
        return descriptor


if len(sys.argv) == 1:
    portal = Portal()
    (root / "portal-ready").touch()
    GLib.MainLoop().run()
elif sys.argv[1] == "--mode":
    dbus.Interface(bus.get_object(SERVICE, PATH), "org.porta.CameraTest").SetMode(sys.argv[2])
elif sys.argv[1] == "--stats":
    result = dbus.Interface(bus.get_object(SERVICE, PATH), "org.porta.CameraTest").Stats()
    import json
    print(json.dumps({str(key): int(value) for key, value in result.items()}))
