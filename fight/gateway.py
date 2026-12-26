"""One localhost endpoint per session. The DSH process only sees a dummy key."""
import http.client
import json
import secrets
import re
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

from contest import MODEL


class Gateway:
    def __init__(self, effort, base, *, key=None, fake=None):
        if (fake is None) == (key is None):
            raise ValueError("choose one transport")
        self.effort, self.base = effort, base
        self.requests = self.metered = self.hit = self.miss = self.output = 0
        self.blocked = False
        self.issue = None
        self.responses = set()
        self.fake = fake
        self._key = key

    def __enter__(self):
        gate = self
        class Handler(BaseHTTPRequestHandler):
            def log_message(self, *args):
                pass

            def do_POST(self):
                gate.serve(self)
        self.server = ThreadingHTTPServer(("127.0.0.1",0),Handler)
        self.path = "/" + secrets.token_hex(18)
        self.url = f"http://127.0.0.1:{self.server.server_port}"+self.path
        self.worker = threading.Thread(target=self.server.serve_forever,daemon=True)
        self.worker.start()
        return self

    def __exit__(self,*args):
        self.server.shutdown()
        self.server.server_close()
        self.worker.join()

    def summary(self):
        return dict(requests=self.requests, metered=self.metered, response_models=sorted(self.responses), cache_hit=self.hit,
                    uncached=self.miss, output=self.output, issue=self.issue,
                    off_peak_estimate_cny=round((self.hit*.02+self.miss+self.output*4)/1e6,5))

    def serve(self,h):
        if h.path.split("?")[0] != self.path+"/v1/messages":
            self.issue = "unexpected path"
            return h.send_error(404)
        size = int(h.headers.get("Content-Length",0))
        if not 0 < size < 96*1024*1024:
            return h.send_error(400)
        raw = h.rfile.read(size)
        req = json.loads(raw)
        effort = req.get("output_config",{}).get("effort")
        tools = [t["name"] for t in req.get("tools",[])]
        if (req.get("model") != MODEL or effort != self.effort or not req.get("stream")
            or req.get("thinking",{}).get("type")=="disabled"
            or any(any(k in t.lower() for k in ["web_search","web_fetch","spawn_agent","subagent"]) for t in tools)):
            self.issue = "model, effort, stream or tools mismatch"
            if self.fake:
                print("offline validation",req.get("model"),effort,req.get("thinking"),tools)
            self.blocked = True
        if self.blocked:
            return h.send_error(403)
        self.requests += 1
        if self.fake:
            return self.fake(h,req)
        conn = http.client.HTTPSConnection("api.deepseek.com", timeout=180)
        start = time.time()
        status = None
        usage = {}
        response_model = None
        stop = False
        try:
            headers = {"x-api-key":self._key, "content-type":"application/json",
                       "anthropic-version":h.headers.get("anthropic-version","2023-06-01"),
                       "accept":"text/event-stream"}
            if h.headers.get("anthropic-beta"):
                headers["anthropic-beta"] = h.headers["anthropic-beta"]
            conn.request("POST","/anthropic/v1/messages",raw,headers)
            reply = conn.getresponse()
            status = reply.status
            if status in (400,401,402,403,404,422):
                self.blocked = True
                self.issue = f"API HTTP {status}"
            h.send_response(status)
            h.send_header("Content-Type",reply.getheader("Content-Type","text/event-stream"))
            h.end_headers()
            for line in reply:
                if line.startswith(b"data:"):
                    try:
                        ev = json.loads(line[5:])
                        msg = ev.get("message") or {}
                        model = msg.get("model")
                        if isinstance(model,str) and re.fullmatch(r"[a-zA-Z0-9_.-]{1,100}",model):
                            response_model = model
                            self.responses.add(model)
                        if ev.get("type")=="message_stop":
                            stop = True
                        u = ev.get("usage") or msg.get("usage") or {}
                        usage.update({k:v for k,v in u.items() if isinstance(v,int)})
                    except (ValueError,AttributeError):
                        pass
                h.wfile.write(line)
                h.wfile.flush()
        except (OSError,http.client.HTTPException) as ex:
            self.issue = type(ex).__name__
            if status is None:
                h.send_error(502)
        finally:
            conn.close()
            self.metered += int("output_tokens" in usage)
            self.hit += usage.get("cache_read_input_tokens",0)
            self.miss += usage.get("input_tokens",0)+usage.get("cache_creation_input_tokens",0)
            self.output += usage.get("output_tokens",0)
            with (self.base/"private"/"usage.jsonl").open("a",encoding="utf8") as log:
                log.write(json.dumps(dict(when=start, end=time.time(), status=status, usage=usage,
                                          response_model=response_model, complete=stop,
                                          effort=self.effort, model=MODEL))+"\n")
