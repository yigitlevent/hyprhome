"""install.sh: a first install, an update, going back, uninstalling, and moving
over from Phantomat. All in a home folder of its own."""
from desk import *

BLOCK = "-- >>> hyprhome >>>"
OLD = """
-- >>> spatial-overview >>>
hl.plugin.load("{data}/spatial-overview/spatialoverview.so")
dofile("{config}/spatialoverview.lua")
-- <<< spatial-overview <<<

-- after it
"""

with Desk("install", "-- mine", plugin=False) as d:
    data, lua, settings = f"{d.dir}/data", f"{d.config}/hyprland.lua", f"{d.config}/hyprhome.lua"
    backups = f"{data}/hyprhome-backups"
    inside = d.env
    outside = {k: v for k, v in d.env.items() if k != "HYPRLAND_INSTANCE_SIGNATURE"}

    def install(*options, env=inside, script=f"{ROOT}/install.sh"):
        done = subprocess.run([script, *options], env=env, capture_output=True, text=True, stdin=subprocess.DEVNULL)
        with open(f"{d.dir}/install.log", "a") as log:
            log.write(f"$ install.sh {' '.join(options)}\n{done.stdout}{done.stderr}\n")
        return done.returncode == 0, done.stdout + done.stderr

    def read(path):
        with open(path) as f:
            return f.read()

    def write(path, text):
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w") as f:
            f.write(text)

    def loaded():
        return "Plugin hyprhome " in d.ctl("plugin", "list")

    before = read(lua)

    # ---- first install, in a running session
    ok, said = install("--restore")
    check("the first install works", ok, said)
    check("it runs right away, without errors", loaded() and not d.ctl("configerrors"), (d.ctl("plugin", "list"), d.ctl("configerrors")))
    check("your own lines are still there", "-- mine" in read(lua) and read(lua).count(BLOCK) == 1, read(lua))
    check("the login restore is on, and runs", "  enabled = true,\n  -- Seconds" in read(settings) and
          wait(lambda: subprocess.run(["pgrep", "-fx", f"{data}/hyprhome/hyprhome-restore start"], capture_output=True).stdout, 5))
    write(settings, read(settings).replace("grid_size = 30", "grid_size = 50"))
    check("saving the settings applies them", wait(lambda: "int: 50" in d.ctl("getoption", "plugin:hyprhome:canvas:grid_size"), 5))
    d.open("a", 2)
    d.open("b", 2)
    d.canvas("open DP-1")
    check("the canvas opens", d.opened() == ["DP-1"])

    # ---- update
    write(settings, read(settings) + "-- changed by me\n")
    ok, said = install()
    check("an update works, and waits for the next login", ok and "Log out" in said and d.opened() == ["DP-1"], said)
    check("it keeps your settings", "-- changed by me" in read(settings) and "  enabled = true," in read(settings))
    check("it is still loaded once", read(lua).count(BLOCK) == 1 and read(lua).count("hl.plugin.load") == 1, read(lua))
    check("nothing is left lying around", not [f for f in os.listdir(f"{data}/hyprhome") if f not in ("hyprhome.so", "hyprhome-restore", "install.sh")])

    # ---- going back, twice
    ok, said = install("--go-back")
    check("going back undoes the update", ok and os.path.exists(f"{data}/hyprhome/hyprhome.so") and read(lua).count(BLOCK) == 1, said)
    ok, said = install("--go-back", script=f"{data}/hyprhome/install.sh")
    check("and then the install, with the installed copy", ok and read(lua) == before and not os.path.exists(settings) and not os.path.exists(f"{data}/hyprhome"), said)
    check("the session goes on until then", loaded() and d.opened() == ["DP-1"] and d.alive())
    check("there is nothing more to go back to", not install("--go-back")[0])
    d.ctl("reload")
    time.sleep(1.5)
    check("reloading takes it out, windows are fine", not loaded() and set(d.windows()) == {"a", "b"} and d.alive(), d.windows())

    # ---- uninstall, with hyprland.lua a link into a folder of dotfiles
    write(f"{d.dir}/dotfiles/hyprland.lua", before)
    os.remove(lua)
    os.symlink(f"{d.dir}/dotfiles/hyprland.lua", lua)
    d.ctl("reload")
    ok, said = install("--no-restore")
    check("installing again works", ok and loaded() and "  enabled = false," in read(settings), said)
    check("and the link is still one", os.path.islink(lua) and not d.ctl("configerrors"), d.ctl("configerrors"))
    ok, said = install("--uninstall")
    check("uninstalling keeps the settings only", ok and read(lua) == before and os.path.exists(settings) and not os.path.exists(f"{data}/hyprhome"), said)
    ok, said = install("--no-restore", env=outside)
    check("installing without Hyprland running", ok and "next login" in said, said)
    ok, said = install("--purge", env=outside)
    check("purging leaves nothing", ok and read(lua) == before and not os.path.exists(settings) and not os.path.exists(backups), said)

    # ---- from Phantomat
    old_lua = before + OLD.format(data=data, config=d.config)
    old_settings = 'hl.config({ plugin = { spatialoverview = { layout = "grid", canvas = { min_zoom = 0.2, persistent = true } } } })\n'
    write(f"{data}/spatial-overview/spatialoverview.so", "old")
    write(f"{data}/spatial-overview/spatialoverview.so.before", "older")
    write(f"{d.config}/spatialoverview.lua", old_settings)
    write(f"{d.config}/spatialoverview-tuning.lua", 'return {\n  ["distortion:strength"] = 0.2,\n  ["grid:columns"] = 3,\n}\n')
    write(f"{d.config}/hyprland.lua.bak.123-spatial-overview", "backup")
    write(f"{d.dir}/state/spatial-overview/canvas-memory.tsv", "camera\tDP-1\t1.0\t2.0\n")
    write(lua, old_lua)
    ok, said = install("--no-restore", env=outside)
    left = [f for f in (*os.listdir(data), *os.listdir(d.config)) if "spatial" in f]
    check("Phantomat is taken out", ok and not left and "spatial" not in read(lua), (said, left))
    check("hyprhome is where it was", read(lua).count(BLOCK) == 1 and read(lua).index(BLOCK) < read(lua).index("-- after it"), read(lua))
    check("its settings come along, without removed ones", "min_zoom = 0.2" in read(settings) and "persistent" not in read(settings))
    tuned = read(f"{d.config}/hyprhome-tuning.lua")
    check("the live changes too", "distortion:strength" in tuned and "grid:columns" not in tuned, tuned)
    check("and where windows were", os.path.exists(f"{d.dir}/state/hyprhome/canvas-memory.tsv"))
    d.ctl("reload")
    time.sleep(1.5)
    check("it loads without errors", loaded() and not d.ctl("configerrors"), d.ctl("configerrors"))
    for _ in range(7):
        install("--no-restore", env=outside)
    check("old backups go, the first one stays", len(os.listdir(backups)) == 6, os.listdir(backups))
    while install("--go-back", env=outside)[0]:
        pass
    check("going all the way back brings Phantomat back", read(lua) == old_lua and read(f"{d.config}/spatialoverview.lua") == old_settings and
          read(f"{data}/spatial-overview/spatialoverview.so") == "old" and not os.path.exists(f"{data}/hyprhome"), os.listdir(data))

    # ---- things it must not do
    write(lua, before + f'hl.plugin.load("/somewhere/spatialoverview.so")\n')
    ok, said = install("--no-restore", env=outside)
    check("a plugin loaded some other way: it says so and changes nothing", not ok and "/somewhere/" in said and BLOCK not in read(lua), said)
    write(lua, before + BLOCK + "\n")
    ok, said = install("--no-restore", env=outside)
    check("damaged lines: the same", not ok and read(lua) == before + BLOCK + "\n", said)
    check("still running", d.alive())
finish()
