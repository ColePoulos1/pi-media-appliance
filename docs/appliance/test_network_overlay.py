"""Exercise the patched ConnMan connect callback without a Wi-Fi radio or a Kodi profile."""
import ast
from pathlib import Path
import sys
from types import SimpleNamespace
from unittest.mock import Mock


def exercise(addon):
    # Extract only this callback. Importing the add-on would register a real D-Bus agent.
    module = ast.parse((addon / "resources/lib/modules/connman.py").read_text())
    cls = next(c for c in module.body if isinstance(c, ast.ClassDef) and c.name == "connman")
    method = next(f for f in cls.body if isinstance(f, ast.FunctionDef) and f.name == "connect_network")
    method.decorator_list = []

    class DBusError(Exception):
        def __init__(self, name):
            self.name = name
            self.message = name

    transport, notify = Mock(), Mock()
    env = dict(dbus_connman=transport, DBusError=DBusError, oe=SimpleNamespace(input_request=False),
               ui_tools=SimpleNamespace(notification=notify))
    exec(compile(ast.Module([method], []), "<patched ConnMan>", "exec"), env)
    item = Mock()
    item.getProperty.return_value = "/synthetic/service"
    window = SimpleNamespace(busy=False, visible=True, menu_connections=Mock())

    def click():
        env["connect_network"](window, item)

    def connecting(path):
        assert path == "/synthetic/service"
        click()  # A repeated OK while ConnMan owns this request.
        raise DBusError("net.connman.Error.InProgress")

    transport.service_connect.side_effect = connecting
    click()
    transport.service_connect.assert_called_once()
    transport.service_disconnect.assert_not_called()
    notify.assert_not_called()
    assert not window.busy

    transport.service_connect.side_effect = DBusError("net.connman.Error.InvalidKey")
    click()
    notify.assert_called_once()
    transport.service_connect.side_effect = None
    click()
    assert transport.service_connect.call_count == 3
    assert not window.busy and window.menu_connections.call_count == 3
    print("PASS: duplicate OK, InProgress, failed password and successful manual retry")


if __name__ == "__main__":
    exercise(Path(sys.argv[1]))
