import importlib.util
from pathlib import Path
import unittest
import tempfile
import json
import sys
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/"tools/benchmarks"))
import runtime_profiles
spec = importlib.util.spec_from_file_location('analyzer', Path(__file__).resolve().parents[1]/'tools/benchmarks/analyze_capture.py')
analyzer = importlib.util.module_from_spec(spec)
spec.loader.exec_module(analyzer)

class CoverageTest(unittest.TestCase):
    def query(self, **changes):
        result=dict(view='Scene',camera_entity=2,width=1280,height=720,pass_='Shadows',detail='Spot shadow 0',expected=2,completed=2,skipped=0,ms=4)
        result['pass']=result.pop('pass_'); result.update(changes); return result
    def test_partial_and_skipped_are_excluded_from_percentiles(self):
        result=analyzer.query_coverage([{'queries':[self.query()]},
            {'queries':[self.query(completed=1,ms=100)]},
            {'queries':[self.query(skipped=1,ms=200)]}])
        row=result['queries'][0]
        self.assertEqual(row['expected'],6)
        self.assertEqual(row['complete_frames'],1)
        self.assertEqual(row['complete_frame_ms']['median'],4)
    def test_views_and_resolutions_are_independent(self):
        result=analyzer.query_coverage([{'queries':[self.query(),self.query(view='Game',width=640,ms=1)]}])
        self.assertEqual(len(result['queries']),2)
    def test_overflow_invalidates_gpu_frame(self):
        result=analyzer.query_coverage([{'queries':[self.query()],'dropped_query_updates':1}])
        self.assertIsNone(result['queries'][0]['complete_frame_ms'])
    def test_legacy_has_no_verified_coverage(self):
        self.assertFalse(analyzer.query_coverage([{}])['has_query_coverage'])
    def test_residual_requires_complete_render_and_children(self):
        q=[self.query(**{'pass':'Render','detail':'Render','ms':10}), self.query()]
        result=analyzer.query_coverage([{'queries':q}])
        self.assertEqual(result['complete_view_residual_interval_ms'][0]['statistics']['median'],6)
        q[1]['completed']=1
        self.assertEqual(analyzer.query_coverage([{'queries':q}])['complete_view_residual_interval_ms'],[])


class FixtureTest(unittest.TestCase):
    def test_source_is_preserved_and_only_requested_shadows_remain(self):
        with tempfile.TemporaryDirectory() as directory:
            root=Path(directory); source=root/'source'; source.mkdir()
            project=source/'project.bengine'
            project.write_text(json.dumps({'scene':'scene.scene'}))
            scene=source/'scene.scene'
            scene.write_text(json.dumps({'entities':[{'id':1,'components':{'code':{},'physics':{},'directional_light':{'shadows':True},'spot_light':{'shadows':True}}}]}))
            original=scene.read_bytes()
            fixture, metadata=runtime_profiles.prepare_fixture(project,root/'fixture','directional_light')
            components=json.loads((fixture.parent/'scene.scene').read_text())['entities'][0]['components']
            self.assertTrue(components['directional_light']['shadows'])
            self.assertFalse(components['spot_light']['shadows'])
            self.assertNotIn('physics',components); self.assertNotIn('code',components)
            self.assertEqual(scene.read_bytes(),original)
            with self.assertRaises(ValueError): runtime_profiles.prepare_fixture(project,source/'recursive','off')
    def test_pairs_alternate_order(self):
        self.assertEqual(list(runtime_profiles.schedule(3)),[(1,'baseline'),(1,'candidate'),(2,'candidate'),(2,'baseline'),(3,'baseline'),(3,'candidate')])

if __name__=='__main__': unittest.main()
