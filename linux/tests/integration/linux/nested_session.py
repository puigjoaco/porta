"""Private test buses never discover or activate the user's desktop services."""
from pathlib import Path
import resource
import shlex


def activity_manager_command():
    """Resolve Plasma's required activity service for explicit, tracked startup."""
    service = Path("/usr/share/dbus-1/services/org.kde.ActivityManager.service")
    return shlex.split(next(line[5:] for line in service.read_text().splitlines() if line.startswith("Exec=")))


def private_bus_command(directory):
    """Block activation/autostarts and set zero core limits before spawning Qt."""
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    directory = Path(directory)
    config = directory / "session-bus.conf"
    # Do not include session.conf, standard_session_servicedirs, service dirs or
    # systemd activation: every service this fixture needs is started explicitly.
    config.write_text('''<busconfig>
  <type>session</type>
  <keep_umask/>
  <listen>unix:tmpdir=/tmp</listen>
  <auth>EXTERNAL</auth>
  <policy context="default">
    <allow send_destination="*" eavesdrop="true"/>
    <allow eavesdrop="true"/>
    <allow own="*"/>
  </policy>
</busconfig>
''')
    autostart = directory / "config/autostart"
    autostart.mkdir(parents=True, exist_ok=True)
    for desktop in Path("/etc/xdg/autostart").glob("*.desktop"):
        (autostart / desktop.name).write_text("[Desktop Entry]\nType=Application\nHidden=true\n")
    # KConfig's updater reads these root-group keys before automatic migrations.
    # This fixture has no user configuration to migrate or secrets to unlock.
    (directory / "config/kconf_updaterc").write_text("autoUpdateDisabled=true\nupdateInfoAdded=true\n")
    (directory / "config/kwalletrc").write_text("[Wallet]\nEnabled=false\n")
    return ["dbus-run-session", "--config-file=" + str(config), "--"]
