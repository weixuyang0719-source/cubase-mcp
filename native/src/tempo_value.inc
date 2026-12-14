// DISABLED: the first version of this operation made the host stop answering.
//
// WHAT HAPPENED, measured:
//   * the reply never arrived; `service-multi-bridge.jsonl` ends with `bridge.busy_stale_recovered`
//     and the request never completed in the log;
//   * every later request timed out, including a bare `status`;
//   * the Cubase PROCESS stayed alive and reported `Responding = True`, so this was not a crash and
//     not a dead process -- the bridge's own thread stopped getting its timer.
//
// THE CAUSE, found by disassembling the function AFTER the hang rather than before the call. The
// operation called `0x315d4e0` directly, on the grounds that the host's own read routine calls it at
// `0x382d573` with one argument. The signature matched. What did not match was the ENVIRONMENT:
//
//     0315d4e0  sub  rsp,0x28
//     0315d4e4  mov  edx,[rip+0x438502a]   ; a global id (0x74e2514)
//     0315d4ea  add  rcx,0x28
//     0315d4ee  call 0x141976050           ; <- a lookup that can TAKE LOCKS
//     0315d4fd  movzx ecx,word ptr [rax+0x18]
//     0315d51c  bt   cx,8
//     0315d542  call qword ptr [rax]       ; further virtual calls, plus a walk
//
// It is a lookup, not a getter. It shifts its argument, calls into what behaves like the C++ runtime
// with a global constant, and then walks a structure with virtual calls. Invoking that from the
// bridge's timer thread, on an object the bridge does not own, is the same class of mistake this
// repository already has a rule about -- except the rule was written for OBJECTS:
//
//     "a slot may only be CALLED once its signature is known from the pinned build"
//
// and the same discipline was never applied to calling a fixed ADDRESS. A signature that is
// plausible is not a signature that is known, and matching the argument COUNT of a call site says
// nothing about whether the function is safe to call from another thread with another owner.
//
// THE CORRECTION. The host gets the object that `0x382d4f0` operates on by calling `0x3741ef0`,
// which disassembles to:
//
//     03741ef0  mov rax,[rcx+0x1c8]
//     03741ef7  ret
//
// a plain field read on whatever `rcx` is. So the two offsets are NOT interchangeable:
//   * `+0x388` is where a tempo LOOKUP happens -- locking, walking, thread-sensitive;
//   * `+0x1c8` is where the tempo-track IMAGE hangs off its owner.
// The rewrite must therefore read the FIELD (`+0x1c8`) instead of invoking the lookup, and it must
// first establish which object owns `+0x1c8` -- `0x382d4f0` is a member function, so its `this` is a
// tempo-related owner the bridge has not yet identified.
//
// RE-ENABLING THIS OPERATION IS A DELIBERATE EDIT, and the preconditions are: (a) the owner of
// `+0x1c8` is identified from the vtable that holds `0x382d4f0`; (b) no call to `0x315d4e0` or any
// other address is made until its disassembly has been read and it is shown not to lock; (c) the
// first live run happens with the host's mailbox known-good, so a hang is unambiguous.

static void inspectTempoValue(FILE* f,const char* argument){
    (void)argument;
    fprintf(f,"\"ok\":false,\"error\":\"inspect_tempo_value_disabled\","
              "\"why\":\"the first version called 0x315d4e0, which disassembles to a LOCKING lookup "
              "rather than a getter, and the host stopped answering its mailbox. The process stayed "
              "alive; the bridge thread stopped getting its timer.\","
              "\"correction\":\"0x3741ef0 (which the host calls at 0x382d505) is `mov rax,[rcx+0x1c8] "
              "; ret`, so +0x388 is the locking LOOKUP and +0x1c8 is the tempo-track IMAGE field. The "
              "rewrite reads the field instead of invoking the lookup, after identifying the owner of "
              "+0x1c8.\","
              "\"status\":\"disabled pending that rewrite; nothing is called\"}");
}
