"""Launch only from the dedicated Windows Codex MCP entry. Fail closed to ordinary Cubase MCP."""
import os,sys,ctypes as C,re
def codex_package(pid):
    k=C.WinDLL("kernel32")
    k.OpenProcess.restype=C.c_void_p
    handle=k.OpenProcess(0x1000,False,pid)
    if not handle:return False
    try:
        family=C.create_unicode_buffer(256)
        if k.GetPackageFamilyName(C.c_void_p(handle),C.byref(C.c_ulong(len(family))),family)!=0:return False
        if family.value!="OpenAI.Codex_2p2nqsd0c76g0":return False
        buf=C.create_unicode_buffer(32768)
        if not k.QueryFullProcessImageNameW(C.c_void_p(handle),0,buf,C.byref(C.c_ulong(len(buf)))):return False
        root=os.path.join(os.environ["ProgramFiles"],"WindowsApps")
        return bool(re.fullmatch(re.escape(root)+r"\\OpenAI\.Codex_[^\\]+__2p2nqsd0c76g0\\app\\resources\\codex\.exe",buf.value,re.I))
    finally:k.CloseHandle(C.c_void_p(handle))
def allowed():
    return (sys.platform=="win32" and os.environ.get("CUBASE_CODEX_LISTEN")=="opt-in-v1"
            and codex_package(os.getppid()))
def start():
    from cubase_mcp import server
    if not allowed():return server.main()
    from gpt.extension import attach,shutdown
    create=server.create_server
    server.create_server=lambda *a,**kw:attach(create(*a,**kw), a[0] if a else kw["studio"])
    try:server.main()
    finally:shutdown()
if __name__=="__main__":start()
