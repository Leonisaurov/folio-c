import importlib.util
import json
import os
import tempfile
import unittest

MODULE_PATH = os.path.join(os.path.dirname(__file__), "visual_review.py")
SPEC = importlib.util.spec_from_file_location("visual_review", MODULE_PATH)
visual_review = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(visual_review)


class VisualReviewHelpersTest(unittest.TestCase):
    def test_manifest_capture_ids_are_unique(self):
        with open(visual_review.MANIFEST, encoding="utf-8") as handle:
            manifest = json.load(handle)
        ids = [capture["id"] for capture in manifest["captures"]]
        self.assertEqual(len(ids), len(set(ids)))

    def test_capture_ids_are_unique_within_one_second(self):
        ids = {visual_review.new_capture_id("folio-2-image") for _ in range(100)}
        self.assertEqual(len(ids), 100)

    def test_failed_duplicate_chain_can_be_reviewed_again(self):
        manifest = {"captures": [
            {"sha256": "abc", "review_status": "error"},
            {"sha256": "abc", "review_status": "duplicada"},
            {"sha256": "def", "review_status": "revisada"},
        ]}
        self.assertEqual(
            visual_review.find_reviewable_duplicates(manifest, "abc"), [])
        self.assertEqual(
            len(visual_review.find_reviewable_duplicates(manifest, "def")), 1)

    def test_review_requires_a_nonempty_final_result(self):
        self.assertTrue(visual_review.review_succeeded(
            0, '{"result":"Hallazgos comprobables"}'))
        self.assertFalse(visual_review.review_succeeded(0, '{"result":""}'))
        self.assertFalse(visual_review.review_succeeded(1, '{"result":"x"}'))
        self.assertFalse(visual_review.review_succeeded(
            0, "TASK RESULT", strict_json=True))

    def test_empty_json_result_overrides_nonempty_stdout(self):
        with tempfile.NamedTemporaryFile(mode="w", encoding="utf-8") as handle:
            json.dump({"result": ""}, handle)
            handle.flush()
            self.assertFalse(visual_review.review_succeeded(
                0, '{"result":"looks complete"}', handle.name,
                strict_json=True))


if __name__ == "__main__":
    unittest.main()