import struct
from pathlib import Path
from types import SimpleNamespace


def test_captions_only_build_repoints_a_load_group(tmp_path, monkeypatch):
    monkeypatch.syspath_prepend(str(Path(__file__).resolve().parents[1] / "tools/modding"))
    import ga2arc
    import ga2scripts

    path = "slg/voicetbl/example.tbl"
    name = path.encode() + b"\x00"
    original = b"stock table"
    replacement = b"#002=Caption fixture\r\n"
    header = struct.pack("<4s4I", b"FSTS", 1, 20, 36, len(name))
    record = struct.pack("<4I", 0, 36 + len(name), len(original), 0)
    pack = header + record + name + original
    images = {"IDX.DAT": b"index", "STRM.DAT": b"base", "SLG.DAT": pack}
    source = SimpleNamespace(
        program=lambda: "SLPM_TEST",
        read=lambda name, off=0, size=None: images[name][off:None if size is None else off + size],
        size=lambda name: len(images[name]),
        image_offset=lambda name: None,
    )
    repointed = []
    index = SimpleNamespace(
        files=dict,
        archive_names=lambda: ["strm.dat"],
        u32=lambda off: 1,
        string=lambda off: "slg.dat",
        group_entries=lambda: [(5, "battle", 2, 0, len(pack), 1)],
        set_group=lambda *args: repointed.append(args),
        data=b"index",
    )
    monkeypatch.setattr(ga2arc, "DiscSource", lambda disc: source)
    monkeypatch.setattr(ga2arc.Pidx, "parse", lambda data: index)
    monkeypatch.setattr(ga2scripts, "load_archive", lambda src, name: SimpleNamespace(files=dict))

    scripts = tmp_path / "scripts"
    scripts.mkdir()
    extras = tmp_path / "tables"
    table = extras / path
    table.parent.mkdir(parents=True)
    table.write_bytes(replacement)
    mods = tmp_path / "mods"

    assert ga2scripts.main(["build", "fixture", str(scripts), str(mods), "--target", "strm", "--extra", str(extras)]) == 0
    assert len(repointed) == 1
    entry, archive, offset, size = repointed[0]
    assert (entry, archive) == (5, 1)
    stream = (mods / "SLPM_TEST" / "STRM.DAT").read_bytes()
    rebuilt = stream[offset:offset + size]
    [(rebuilt_path, item, length, stored)] = ga2arc.fsts_entries(rebuilt)
    assert (rebuilt_path, length, stored) == (path, len(replacement), 0)
    assert rebuilt[item:item + length] == replacement
