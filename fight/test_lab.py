"""Fast tests with synthetic clocks, submissions and HTTP responses only."""
import http.client
import json
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch
import contest as c
from gateway import Gateway


def result(seconds, code=0):
    return dict(seconds=seconds, session="session-1", final=not code,
                code=code, reason={"kind":"completed" if not code else "error"})


class TestContest(unittest.TestCase):
    def setUp(self):
        c.LOCAL.mkdir(exist_ok=True)
        self.temp=tempfile.TemporaryDirectory(dir=c.LOCAL)
        prompt_patch=patch("contest.prompt",side_effect=lambda action,used:f"offline {action} {int(used)}")
        prompt_patch.start()
        self.addCleanup(prompt_patch.stop)
        self.addCleanup(self.temp.cleanup)
        self.base=Path(self.temp.name)
        for d in ("work","private"):
            (self.base/d).mkdir()
        c.dump(self.base/"private"/"protected.json",{})
        self.gate=Gateway("max",self.base,fake=lambda h,r:None)

    def test_clock(self):
        self.assertEqual(c.decision(2699.9,result(1)),"early")
        self.assertEqual(c.decision(2700,result(1)),"submitted")
        self.assertEqual(c.decision(3599,result(1,1)),"error")
        self.assertEqual(c.decision(3600,result(1,1)),"deadline")

    def test_resume_and_seal(self):
        calls=[]
        scripted=iter((result(421),result(80,1),result(2199)))
        def run(base,gate,text,sid,limit):
            calls.append((text,sid,limit))
            gate.requests+=1
            (base/"work"/"player.cpp").write_text("template",encoding="utf8")
            return next(scripted)
        meta=dict(attempts=[])
        self.assertEqual(c.supervise(self.base,self.gate,meta,run,lambda n:None),"submitted")
        self.assertEqual(calls,[("offline start 0",None,3600),
            ("offline early 421","session-1",3179),("offline error 501","session-1",3099)])
        self.assertEqual(meta["used"],2700)
        self.assertEqual(c.sha(self.base/"sealed"/"player.cpp"),meta["files"]["player.cpp"])
        with self.assertRaises(FileExistsError):
            c.seal(self.base,meta)

    def test_change_clock_stops(self):
        def run(base,*_):
            c.dump(base/"work"/"clock.json",{"deadline":1})
            return result(2700)
        rec=dict(attempts=[])
        with self.assertRaises(RuntimeError):
            c.supervise(self.base,self.gate,rec,run)
        self.assertEqual(rec["state"],"review")
        self.assertTrue(rec["clock_changed"])
        self.assertFalse((self.base/"sealed").exists())

    def test_rates(self):
        from status import peak, cost, CHINA
        from datetime import datetime
        def when(hour,minute):
            return datetime(2026,12,25,hour,minute,tzinfo=CHINA).timestamp()
        self.assertEqual([peak(when(*t)) for t in [(11,59),(12,0),(13,59),(14,0)]],[True,False,False,True])
        parts={"status":200,"complete":True,"usage":{"cache_read_input_tokens":1_000_000,
               "input_tokens":1_000_000,"output_tokens":1_000_000}}
        bill=cost([dict(parts,when=when(12,10)),dict(parts,when=when(14,20))])
        self.assertEqual(bill["peak_requests"],1)
        self.assertAlmostEqual(bill["cny"],15.06)

    def test_hard_stop(self):
        def run(*_):
            return dict(result(3600,1),deadline=True)
        meta=dict(attempts=[])
        self.assertEqual(c.supervise(self.base,self.gate,meta,run),"deadline")
        self.assertFalse(meta["files"])

    def test_refuse_wrong_effort(self):
        with self.gate as g:
            conn=http.client.HTTPConnection("127.0.0.1",g.server.server_port,timeout=3)
            req=dict(model=c.MODEL,output_config=dict(effort="high"),stream=True)
            conn.request("POST",g.path+"/v1/messages",json.dumps(req))
            self.assertEqual(conn.getresponse().status,403)
            self.assertTrue(g.blocked)
            self.assertEqual(g.requests,0)
            conn.close()

    def test_transport_offline(self):
        data=[b'data: {"message":{"usage":{"cache_read_input_tokens":1000,"input_tokens":15}}}\n',
              b'data: {"usage":{"output_tokens":30}}\n']
        with patch("gateway.http.client.HTTPSConnection") as mock, Gateway("high",self.base,key="offline-dummy") as g:
            response=mock.return_value.getresponse.return_value
            response.status=200
            response.getheader.return_value="text/event-stream"
            response.__iter__.return_value=iter(data)
            conn=http.client.HTTPConnection("127.0.0.1",g.server.server_port,timeout=3)
            req=dict(model=c.MODEL,output_config=dict(effort="high"),stream=True)
            conn.request("POST",g.path+"/v1/messages",json.dumps(req))
            self.assertEqual(conn.getresponse().read(),b"".join(data))
            conn.close()
            mock.assert_called_once_with("api.deepseek.com",timeout=180)
            self.assertEqual(mock.return_value.request.call_args.args[1],"/anthropic/v1/messages")
            self.assertEqual((g.hit,g.miss,g.output),(1000,15,30))
            self.assertEqual(json.loads((self.base/"private"/"usage.jsonl").read_text())["effort"],"high")
            self.assertNotIn("offline-dummy",(self.base/"private"/"usage.jsonl").read_text())


if __name__=="__main__":
    unittest.main()
