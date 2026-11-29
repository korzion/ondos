"""File name check of the playback tool's listen mode. No broker needed, so these run on every OS in CI."""
import pytest

from shared.tools.replay import recording_path


@pytest.mark.parametrize("name", ["20261204-140500.jsonl", "20261204-140500-2.jsonl"])
def test_listen_takes_a_recording_file_name(tmp_path, name):
    assert recording_path(tmp_path, name) == tmp_path / name


@pytest.mark.parametrize("name", [
    None, 3, "", "../secret.jsonl", "..\\secret.jsonl", "sub/g.jsonl", "sub\\g.jsonl",
    "/etc/g.jsonl", "C:\\g.jsonl", "C:g.jsonl", ".hidden.jsonl", "..", "g.txt", "g.jsonl.bak",
])
def test_listen_refuses_other_file_names(tmp_path, name):
    # cs/command replay comes from the bus, so its file must stay inside the recordings folder.
    assert recording_path(tmp_path, name) is None
