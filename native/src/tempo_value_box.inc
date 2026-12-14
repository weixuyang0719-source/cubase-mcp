// The historical numeric-control heuristic has no verified Tempo dialog identity.
static HWND tempoValueBoxEdit(HWND* owner, int* editCount, int* visibleCount) {
    if (owner) *owner = nullptr;
    if (editCount) *editCount = 0;
    if (visibleCount) *visibleCount = 0;
    return nullptr;
}
static int tempoValueBoxRead(HWND, wchar_t* out, int capacity) {
    if (out && capacity > 0) out[0] = 0;
    return -1;
}
