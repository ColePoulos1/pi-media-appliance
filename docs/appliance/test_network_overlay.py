"""Exercise the patched Connections UI without a Wi-Fi radio or a Kodi profile."""
import ast
import asyncio
from pathlib import Path
import re
import sys
from types import SimpleNamespace
from unittest.mock import AsyncMock, Mock


def load(path, name, env, cls=None):
    # Importing the add-on would register a real D-Bus agent.
    node = ast.parse(path.read_text(), filename=str(path))
    if cls:
        node = next(c for c in node.body if isinstance(c, ast.ClassDef) and c.name == cls)
    method = next(f for f in node.body if isinstance(f, (ast.FunctionDef, ast.AsyncFunctionDef))
                  and f.name == name)
    method.decorator_list = []
    exec(compile(ast.Module([method], []), str(path), "exec"), env)
    return env[name]


def check_timeout(lib):
    interface = SimpleNamespace(Connect=AsyncMock(return_value=[]))
    proxy = AsyncMock(return_value=interface)
    bus = {"net.connman": {"/synthetic/service": SimpleNamespace(get_async_interface=proxy)}}
    call = load(lib / "dbus_utils.py", "call_async_method",
                dict(BUS=bus, dbussy=SimpleNamespace(DBUS=SimpleNamespace(TIMEOUT_USE_DEFAULT=-1)),
                     convert_from_dbussy=lambda data: data))
    connect = load(lib / "dbus_connman.py", "service_connect",
                   dict(BUS_NAME="net.connman", INTERFACE_SERVICE="net.connman.Service",
                        dbus_utils=SimpleNamespace(run_method=call)))
    asyncio.run(connect("/synthetic/service"))
    assert 240 < proxy.await_args.kwargs["timeout"] < 300
    interface.Connect.assert_awaited_once_with()
    asyncio.run(call("net.connman", "/synthetic/service", "other.interface", "Connect"))
    proxy.assert_awaited_with("other.interface", timeout=-1)


def check_connections_menu(lib):
    tree = ast.parse((lib / "modules/connman.py").read_text())
    cls = next(c for c in tree.body if isinstance(c, ast.ClassDef) and c.name == "connman")
    menu = next(ast.literal_eval(node.value) for node in cls.body
                if isinstance(node, ast.Assign) and node.targets[0].id == "menu")
    oe = Mock(dictModules={"connman": SimpleNamespace(ENABLED=True, menu=menu),
                           "system": SimpleNamespace(ENABLED=True, menu={"1": menu["3"]})},
              listObject={"list": 1100, "netlist": 1200})
    init = load(lib / "oeWindows.py", "onInit", dict(oe=oe, log=Mock()), "mainWindow")
    window = Mock(isChild=False, network_only=True)
    init(window)
    window.addMenuItem.assert_called_once()
    label, props = window.addMenuItem.call_args.args
    assert label == 32100 and props["menuLoader"] == "menu_connections"
    window.network_only = False
    window.addMenuItem.reset_mock()
    init(window)
    assert window.addMenuItem.call_count == 3


def check_network_actions(lib):
    # Settings is already using Dialog.select when it launches the network add-on.
    dialog, transport = Mock(), Mock()
    dialog.select.side_effect = AssertionError("Settings owns the select dialog")
    strings = (lib.parent / "language/resource.language.en_gb/strings.po").read_text()
    labels = {int(key): label for key, label in
              re.findall(r'msgctxt "#(\d+)"\nmsgid "([^"]+)"', strings)}
    oe = SimpleNamespace(_=labels.__getitem__)
    env = dict(oe=oe, xbmcgui=SimpleNamespace(Dialog=lambda: dialog), dbus_connman=transport,
               log=Mock())
    methods = {name: load(lib / "modules/connman.py", name, env, "connman")
               for name in ("open_context_menu", "connect_network", "disconnect_network",
                            "delete_network")}
    module = type("connman", (), methods)()
    module.busy, module.visible, module.agent = False, True, SimpleNamespace()
    module.menu_connections, module.configure_network = Mock(), Mock()
    oe.dictModules = {"connman": module}
    click = load(lib / "oeWindows.py", "onClick", env, "mainWindow")
    window = Mock(buttons={}, guiLists=[1100, 1200], guiMenList=1000, isChild=False)
    menu, row = Mock(), Mock()
    menu.getSelectedItem.return_value.getProperty.return_value = "connman"
    window.getControl.side_effect = {1000: menu, 1100: row, 1200: row}.__getitem__
    item = row.getSelectedItem.return_value
    props = dict(entry="/synthetic/service", modul="connman", action="open_context_menu",
                 netType="wifi", State="online", Favorite="1")
    item.getProperty.side_effect = lambda key: props.get(key, "")
    item.getLabel.return_value = "Test Wi-Fi"

    def choose(index, actions):
        dialog.contextmenu.return_value = index
        click(window, 1100 if window.isChild else 1200)
        dialog.contextmenu.assert_called_once_with(actions)
        dialog.contextmenu.reset_mock()

    saved = ["Disconnect", "Edit", "Forget Network"]
    choose(-1, saved)
    assert not transport.mock_calls
    choose(0, saved)
    transport.service_disconnect.assert_called_once_with(props["entry"])
    props["State"] = "ready"
    choose(1, saved)
    module.configure_network.assert_called_once_with(item)
    dialog.yesno.return_value = False
    choose(2, saved)
    dialog.yesno.assert_called_once_with("Forget Network",
                                         "Forget Test Wi-Fi and remove its saved Wi-Fi settings?")
    transport.service_remove.assert_not_called()
    dialog.yesno.return_value = True
    choose(2, saved)
    transport.service_remove.assert_called_once_with(props["entry"])
    props["netType"] = "ethernet"
    choose(-1, ["Disconnect", "Edit"])
    props.update(netType="wifi", State="idle")
    choose(0, ["Connect", "Edit", "Forget Network"])
    transport.service_connect.assert_called_once_with(props["entry"])
    props["Favorite"] = "0"
    choose(-1, ["Connect"])

    window.isChild = True
    props.update(typ="multivalue", values="dhcp|manual|off", value="manual", action="")
    choose(1, ["manual", "dhcp", "off"])
    item.setProperty.assert_called_once_with("value", "dhcp")


def exercise(addon):
    lib = addon / "resources/lib"
    defaults = ast.parse((lib / "defaults.py").read_text())
    updates = next(item.value for item in defaults.body if isinstance(item, ast.Assign)
                   and getattr(item.targets[0], "id", None) == "updates")
    assert ast.literal_eval(updates)["ENABLED"] is False
    system = ast.parse((lib / "modules/system.py").read_text())
    assert not any(isinstance(node, ast.FunctionDef) and node.name in {"do_backup", "do_restore"}
                   for node in ast.walk(system))
    assert not any(isinstance(node, ast.Constant) and node.value in {"do_backup", "do_restore"}
                   for node in ast.walk(system))
    # Even an older profile with notifications enabled cannot start the stock updater.
    module = SimpleNamespace(connman=Mock())
    importer = Mock(return_value=module)
    env = dict(os=SimpleNamespace(listdir=lambda _: ["updates.py", "updates.pyc", "connman.pyc"]),
               __cwd__="fixture", __oe__=Mock(), dictModules={}, defaults=SimpleNamespace(),
               __import__=importer, log=Mock())
    load(lib / "oe.py", "load_modules", env)()
    importer.assert_called_once_with("connman")
    assert set(env["dictModules"]) == {"connman"}
    check_connections_menu(lib)
    check_network_actions(lib)
    check_timeout(lib)

    class DBusError(Exception):
        def __init__(self, name):
            self.name = name
            self.message = name

    transport, notify = Mock(), Mock()
    env = dict(dbus_connman=transport, DBusError=DBusError, oe=SimpleNamespace(input_request=False),
               ui_tools=SimpleNamespace(notification=notify))
    connect = load(lib / "modules/connman.py", "connect_network", env, "connman")
    report = load(lib / "modules/connman.py", "report_error", env, "Agent")
    item = Mock()
    item.getProperty.return_value = "/synthetic/service"
    window = SimpleNamespace(busy=False, visible=True, menu_connections=Mock(), agent=SimpleNamespace())

    def click():
        connect(window, item)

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

    def failed(path):
        report(window.agent, path, "invalid-key")
        raise DBusError("net.connman.Error.Failed")

    transport.service_get_properties.return_value = {"State": "failure"}
    transport.service_connect.side_effect = failed
    click()
    notify.assert_called_once_with("invalid-key", "Network Error")
    notify.reset_mock()
    transport.service_connect.side_effect = None
    click()
    assert transport.service_connect.call_count == 3
    assert not window.busy and window.menu_connections.call_count == 3

    transport.service_connect.side_effect = DBusError("org.freedesktop.DBus.Error.NoReply")
    for state in ("association", "configuration", "ready", "online"):
        transport.service_get_properties.return_value = {"State": state}
        click()
        transport.service_get_properties.assert_called_with("/synthetic/service")
    transport.service_get_properties.return_value = {"State": "idle"}
    transport.service_connect.side_effect = DBusError("net.connman.Error.AlreadyConnected")
    click()
    transport.service_connect.side_effect = DBusError("net.connman.Error.Failed")
    env["oe"].input_request = True  # The keyboard agent aborted.
    click()
    assert not env["oe"].input_request
    notify.assert_not_called()
    click()
    notify.assert_called_once_with("net.connman.Error.Failed", "Network Error")

    # A freshly typed key should get one silent retry for the same service.
    keyboard = Mock()
    keyboard.return_value.getText.return_value = "synthetic-key"
    env["xbmc"] = SimpleNamespace(Keyboard=keyboard)
    env["oe"]._ = str
    env["oe"].xbmcm = SimpleNamespace(waitForAbort=Mock(return_value=False))
    request = load(lib / "modules/connman.py", "request_input", env, "Agent")

    def associate(path):
        assert request(window.agent, path, {"Passphrase": {}}) == {"Passphrase": "synthetic-key"}
        if transport.service_connect.call_count == 1 or persistent:
            failed(path)

    transport.service_connect.side_effect = associate
    for state, persistent, abort, attempts in [
            ("failure", False, False, 2), ("idle", True, False, 2),
            ("online", False, False, 1), ("failure", False, True, 1)]:
        notify.reset_mock()
        transport.service_connect.reset_mock()
        keyboard.reset_mock()
        env["oe"].xbmcm.waitForAbort.return_value = abort
        transport.service_get_properties.return_value = {"State": state}
        click()
        keyboard.assert_called_once_with("", "32147", True)
        assert transport.service_connect.call_count == attempts
        assert not window.busy and window.agent.retry_passphrase is None
        if persistent:
            notify.assert_called_once_with("invalid-key", "Network Error")
        else:
            notify.assert_not_called()

    # A different service cannot receive the previous service's password.
    window.agent.connecting = "/synthetic/service"
    window.agent.retrying = True
    window.agent.retry_passphrase = "first-key"
    keyboard.return_value.getText.return_value = "second-key"
    assert request(window.agent, "/other", {"Passphrase": {}}) == {"Passphrase": "second-key"}
    print("PASS: network actions, editor, timeout, duplicate OK, connection states, cancellation, "
          "failed password and bounded same-service retry")


if __name__ == "__main__":
    exercise(Path(sys.argv[1]))
