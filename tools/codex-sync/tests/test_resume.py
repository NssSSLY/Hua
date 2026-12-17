import json
import tempfile
import unittest
from pathlib import Path

from support import TOOL_ROOT, cli, make_repo


class ResumeTest(unittest.TestCase):
    def test_renders_portable_documents_and_latest_checkpoint(self):
        with tempfile.TemporaryDirectory(dir=TOOL_ROOT) as directory:
            root = make_repo(Path(directory))
            cli(root, "init")
            sync = root / ".codex-sync"
            (sync / "PROJECT_CONTEXT.md").write_text("# 项目\n\n晋中麻将\n", encoding="utf-8")
            (sync / "TODO.md").write_text("# TODO\n\n- 验证双机恢复\n", encoding="utf-8")
            cli(root, "checkpoint", "--summary", "已完成解析器", "--decision", "使用 Git", "--todo", "验证双机恢复")
            output = cli(root, "resume").stdout
            project_id = json.loads((sync / "project.json").read_text(encoding="utf-8"))["project_id"]
            for expected in ("Codex 项目恢复上下文", project_id, "晋中麻将", "使用 Git", "验证双机恢复", "已完成解析器", "最新检查点", "近期历史"):
                self.assertIn(expected, output)

    def test_compact_snapshot_preserves_evidence_without_replaying_history(self):
        with tempfile.TemporaryDirectory(dir=TOOL_ROOT) as directory:
            root = make_repo(Path(directory))
            cli(root, "init")
            sync = root / ".codex-sync"
            metadata = sync / "project.json"
            data = json.loads(metadata.read_text(encoding="utf-8"))
            data["compact_context"] = True
            metadata.write_text(json.dumps(data), encoding="utf-8")
            (sync / "history" / "old.jsonl").write_text('{"summary":"old-plan"}', encoding="utf-8")
            for i in range(15):
                (root / f"file{i}.txt").write_text("test", encoding="utf-8")
            cli(root, "checkpoint", "--goal", "检查布局", "--summary", "通过",
                "--decision", "本轮决定", "--todo", "下一项", "--blocker", "待实机")
            text = cli(root, "resume").stdout
            for expected in ("检查布局", "通过", "待实机", "git status --short"):
                self.assertIn(expected, text)
            self.assertEqual(text.count("本轮决定"), 1)
            self.assertEqual(text.count("下一项"), 1)
            self.assertNotIn("old-plan", text)
            self.assertNotIn("file14.txt", text)
            record = next((sync / "checkpoints").glob("*.json"))
            self.assertIn("file14.txt", json.loads(record.read_text(encoding="utf-8"))["modified_files"])
