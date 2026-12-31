"""Plan complete dependency sets per request. Removal never needs the network."""
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import re
import tempfile

from deb import NAME, compare, data_member, download, resolve
from store import relative, target, unpack

SERVICE_DIRS = ("usr/lib/systemd/system/", "lib/systemd/system/", "etc/systemd/system/", "etc/init.d/")


def reuse(previous, root, paths):
    for name in paths:
        path = relative(name)
        os.link(previous / path, target(root, path), follow_symlinks=False)


def office_registry(root, files):
    # Debian's postinst normally populates this with ucf. Only supply the
    # packaged default for this exact dangling link, inside the new generation.
    share = Path("usr/lib/libreoffice/share")
    source = share / ".registry/main.xcd"
    link = share / "registry/main.xcd"
    config = Path("etc/libreoffice/registry/main.xcd")
    if str(source) not in files or str(link) not in files or os.path.lexists(root / config):
        return
    if ((root / link).is_symlink() and os.readlink(root / link) == os.path.relpath(config, link.parent)
            and not (root / source).is_symlink() and (root / source).is_file()):
        target(root, config).symlink_to(os.path.relpath(source, config.parent))


def fetch(folder, name, rec):
    archive = folder / name
    download(rec["URL"], archive, rec["Size"], rec["SHA256"])
    return archive


def plan(index, app):
    closure = resolve(index, [app, "libc6"])
    extra = []
    if app.startswith("libreoffice") and index.get("libreoffice-gtk3"):
        extra.append("libreoffice-gtk3")
    if "libqt6gui6" in closure and index.get("qt6-wayland"):
        extra.append("qt6-wayland")
    if "libqt5gui5t64" in closure and index.get("qtwayland5"):
        extra.append("qtwayland5")
    if "libx11-6" in closure and "libwayland-client0" not in closure and not extra:
        extra.append("xwayland")
    if "libegl1" in closure and index.get("libegl-mesa0"):
        extra.extend(["libegl-mesa0", "libgl1-mesa-dri"])
    if extra:
        closure = resolve(index, [app, "libc6", *extra])
    return closure


def change(store, action, name, index=None, exports=None):
    if os.geteuid() == 0:
        raise PermissionError("Install as the desktop user")
    if not re.fullmatch(NAME, name) or action not in ("install", "remove", "update"):
        raise ValueError("Unknown action")

    def assemble(root, old):
        requests = old.get("requests", {}).copy()
        packages = old.get("packages", {})
        selected = {}
        if action == "remove":
            if name not in requests:
                raise ValueError("Not installed")
            del requests[name]
            for closure in requests.values():
                selected.update((p, packages[p]) for p in closure)
        else:
            if action == "update" and name not in requests:
                raise ValueError("Not installed")
            requests[name] = []
            for app in requests:
                closure = plan(index, app)
                requests[app] = sorted(closure)
                selected.update(closure)
        state = {"requests": requests, "packages": {}} if requests else {}
        todo = []
        for package, rec in selected.items():
            current = packages.get(package)
            if current and compare(current["Version"], rec["Version"]) > 0:
                raise ValueError(f"Refusing downgrade of {package}")
            if current and current["SHA256"] == rec["SHA256"]:
                reuse(store.current / "files", root, current["files"])
                state["packages"][package] = current
            else:
                todo.append(package)

        with tempfile.TemporaryDirectory(dir=root.parent) as work, ThreadPoolExecutor(4) as pool:
            for start in range(0, len(todo), 4):
                jobs = {p: pool.submit(fetch, Path(work), p, selected[p])
                        for p in todo[start:start + 4]}
                for p, job in jobs.items():
                    archive = job.result()
                    with data_member(archive) as stream:
                        files = unpack(stream, root)
                    archive.unlink()
                    rec = selected[p]
                    state["packages"][p] = {"Version": rec["Version"], "SHA256": rec["SHA256"],
                                            "files": files}
        # A dependency can become an explicit request without another download.
        # Check the complete staged selection and always allow offline removal.
        if action != "remove":
            for app in requests:
                if app not in state["packages"]:
                    raise ValueError(f"Select a concrete package for {app}")
                if any(f.startswith(SERVICE_DIRS) for f in state["packages"][app]["files"]):
                    raise ValueError(f"{app} ships a system service")
        if "libreoffice-common" in selected:
            office_registry(root, state["packages"]["libreoffice-common"]["files"])
        if exports:
            exports.prepare(root, old, state)
        return state

    return store.change(assemble, exports.publish if exports else None)
