"""Offline rehearsal. Only local, scripted responses, no real model or key."""
import json
import secrets
import contest as c
from gateway import Gateway


def reply(h, req, *, command_override=None):
    tools = {t["name"]:t for t in req["tools"]}
    assert "pwsh" in tools and "read" in tools
    should_call = "tool_result" not in json.dumps(req["messages"])
    tool = next((t for t in tools if "pwsh" in t or "powershell" in t),None)

    h.send_response(200)
    h.send_header("Content-Type","text/event-stream")
    h.end_headers()
    def send(kind, **fields):
        data=json.dumps(dict(type=kind,**fields))
        h.wfile.write(f"event: {kind}\ndata: {data}\n\n".encode())
    send("message_start",message=dict(id="msg_rehearsal",type="message",role="assistant",
        content=[],model=c.MODEL,stop_reason=None,stop_sequence=None,usage=dict(input_tokens=4,output_tokens=0)))
    if should_call:
        command = ("python clock.py; if ($LASTEXITCODE -ne 0) {exit 1}; "
                   "python build.py template.cpp; if ($LASTEXITCODE -ne 0) {exit 2}; "
                   "python match.py duel template.cpp mid --games 2; if ($LASTEXITCODE -ne 0) {exit 3}; "
                   "Set-Content -LiteralPath diagnostic.txt -Value ('READY-' + 456); "
                   "Get-Content -LiteralPath diagnostic.txt")
        payload = dict(description="Run the offline local diagnostic",command=command_override or command,timeoutMs=45000)
        send("content_block_start",index=0,content_block=dict(type="tool_use",id="toolu_local",name=tool,input={}))
        send("content_block_delta",index=0,delta=dict(type="input_json_delta",partial_json=json.dumps(payload)))
    else:
        send("content_block_start",index=0,content_block=dict(type="text",text=""))
        send("content_block_delta",index=0,delta=dict(type="text_delta",text="OK"))
    send("content_block_stop",index=0)
    send("message_delta",delta=dict(stop_reason="tool_use" if should_call else "end_turn",stop_sequence=None),usage=dict(output_tokens=1))
    send("message_stop")


def rehearsal(effort):
    base=c.LOCAL/("check-"+secrets.token_hex(6))
    base.mkdir(exist_ok=False)
    print(base.name,effort,flush=True)
    c.prepare(base)
    c.clock(base,0)
    with Gateway(effort,base,fake=reply) as gate:
        res=c.run_dsh(base,gate,"Offline diagnostic",None,35)
        print("offline requests",gate.requests,"tools",res["tools"])
        assert res["code"]==0 and res["final"] and res["session"] and gate.requests and not gate.blocked
        assert res["tools"]==1 and not res["tool_errors"] and (base/"work"/"template.exe").exists()
        assert (base/"work"/"diagnostic.txt").read_text().strip()=="READY-456"
        again=c.run_dsh(base,gate,"Offline resume",res["session"],20)
        assert again["session"]==res["session"] and again["final"] and again["code"]==0
        print(effort, "compile + resume OK")


if __name__=="__main__":
    c.verify()
    for level in ("max","high"):
        rehearsal(level)
