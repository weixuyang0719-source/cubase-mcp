// D97, read-only. Same transport API as transport_status, with the project
// pinned and verified throughout. No command dispatch, waiting or message pump.
// Wire: inspect_transport_playback:play|stop:expected_pid=...:expected_root=...
static void inspectTransportPlayback(FILE* f, const char* wire) {
    const bool play = wire && !strncmp(wire, "play:", 5);
    p0_transport::Request request;
    if (!wire || (!play && strncmp(wire, "stop:", 5)) ||
        !p0_transport::parse(wire + 5, p0_transport::Action::Inspect, request)) {
        controlError(f, "invalid_scoped_playback_request");
        return;
    }
    p0_transport::Scope scope;
    if (!scope.begin(request)) {
        controlError(f, "transport_active_project_unavailable_or_changed");
        return;
    }
    NativeTransportState state;
    const char* error = nullptr;
    if (!readNativeTransport(state, &error)) {
        controlError(f, error ? error : "transport_state_unavailable");
        return;
    }
    if (!scope.current()) {
        controlError(f, "transport_active_project_changed_during_inspect");
        return;
    }
    const bool settled = play ? state.playing : (!state.playing && !state.recording);
    // While pending there is no musical position to annotate yet. A terminal
    // snapshot carries the whole ordinary grid, including its own error if any.
    if (settled) {
        fputs("\"time_grid\":{", f);
        inspectTimeGrid(f, nullptr);  // closes the nested object
        fputc(',', f);
        if (!scope.current()) {
            controlError(f, "transport_active_project_changed_during_grid");
            return;
        }
    }
    fprintf(f, "\"ok\":true,\"read_only\":true,\"submitted\":false,\"verified\":true,"
               "\"readback_observed\":true,\"active_root\":\"%llx\",\"target\":\"%s\",\"after\":{",
            static_cast<unsigned long long>(request.root), play ? "play" : "stop");
    emitNativeTransportState(f, state);
    fputs("}}", f);
}

// writeSnapshot calls this synchronously on the same UI thread as Transport.
// The predicate is Cubase's native playback state. Stop also clears an armed
// Record. The command is never queued here and no callback is pumped.
static void setTransportPlayback(FILE* f, const char* wire) {
    // Internal fallback only. A manual restart, armed recording or a cursor
    // change between Stop, Move and Resume takes precedence over this request.
    std::string_view tail(wire ? wire : "");
    std::string_view op;
    if (!p0_transport::take(tail, "", op) || tail.empty()) {
        fputs("\"submitted\":false,", f);
        controlError(f, "invalid_scoped_playback_request");
        return;
    }
    const auto split = op.find('=');
    const auto name = op.substr(0, split);
    const bool position = name == "position_if_stopped";
    const bool locators = name == "locators_if_stopped";
    const bool resume = name == "play_after_move";
    const bool pause = op == "stop_for_move";
    double stoppedAt = 0;
    if (position || locators || resume) {
        if (split == std::string_view::npos || !p0_transport::seconds(op.substr(split + 1), stoppedAt)) {
            fputs("\"submitted\":false,", f);
            controlError(f, "invalid_transport_position_guard");
            return;
        }
        if (!resume) {
            p0_transport::run(f, tail.data(), position ? p0_transport::Action::Position :
                                                       p0_transport::Action::Locators, &stoppedAt);
            return;
        }
    } else if (!pause && op != "play" && op != "stop") {
        fputs("\"submitted\":false,", f);
        controlError(f, "invalid_scoped_playback_request");
        return;
    }
    const bool play = resume || op == "play";
    p0_transport::Request request;
    auto refuse = [f](const char* error) {
        fputs("\"submitted\":false,\"accepted\":false,", f);
        controlError(f, error);
    };
    if (!p0_transport::parse(tail, p0_transport::Action::Inspect, request)) {
        refuse("invalid_scoped_playback_request");
        return;
    }
    p0_transport::Scope scope;
    if (bridgeStopping || !scope.begin(request)) {
        refuse("transport_active_project_unavailable_or_changed");
        return;
    }
    auto reached = [play](const NativeTransportState& s) {
        return play ? s.playing : (!s.playing && !s.recording);
    };
    auto permitted = [pause, resume, stoppedAt](const NativeTransportState& s) {
        if (resume) return !s.playing && !s.recording && s.position == stoppedAt;
        if (pause) return s.playing && !s.recording;
        return true;
    };
    NativeTransportState state;
    const char* error = nullptr;
    if (!readNativeTransport(state, &error) || !scope.current() || !permitted(state)) {
        refuse(error ? error : "transport_precondition_changed");
        return;
    }
    bool sent = false;
    Result result{};
    const bool lookupNeeded = !reached(state);
    if (lookupNeeded) {
        // The same native service, category and actions as controlNativeTransport.
        // Resolve the service before the final guard. A reentrant lookup can
        // switch projects or complete an operator's transport action.
        using Lookup = Result(*)(void*,const unsigned char*,void**);
        using Command = Result(*)(void*,const char*,const char*);
        BridgeUnknown* service = nullptr;
        struct Release { BridgeUnknown*& ptr; ~Release(){ if (ptr) ptr->release(); } } release{service};
        if (slot<Lookup>(liveBroker,3)(liveBroker,commandServiceID,
                reinterpret_cast<void**>(&service)) != OK || !service) {
            refuse("command_service_unavailable");
            return;
        }
        if (!readNativeTransport(state, &error) || !scope.current() || bridgeStopping || !permitted(state)) {
            refuse(error ? error : "transport_precondition_changed");
            return;
        }
        if (!reached(state)) {
            sent = true;
            result = slot<Command>(service,7)(service,"Transport",play ? "Start" : "Stop");
        }
    }
    // Any failure beyond this point preserves submission evidence. In particular
    // a lost project must not fall back to an unscoped Stop on a different song.
    fprintf(f, "\"submitted\":%s,\"accepted\":%s,\"dispatch_result\":",
            sent ? "true" : "false", sent && result == OK ? "true" : "false");
    if (sent) fprintf(f, "%d", static_cast<int>(result)); else fputs("null", f);
    fputc(',', f);
    if (sent && result != OK) {
        controlError(f, "transport_command_not_accepted");
        return;
    }
    const bool observed = !lookupNeeded || readNativeTransport(state, &error);
    if (lookupNeeded && !scope.current()) {
        fputs("\"same_project\":false,", f);
        controlError(f, "transport_active_project_changed_after_command");
        return;
    }
    const bool completed = observed && reached(state);
    if (!sent && !completed) {
        controlError(f, "transport_precondition_changed");
        return;
    }
    if (completed) {
        fputs("\"time_grid\":{", f);
        inspectTimeGrid(f, nullptr);
        fputc(',', f);
        if (!scope.current()) {
            fputs("\"same_project\":false,", f);
            controlError(f, "transport_active_project_changed_during_grid");
            return;
        }
    }
    const char* seen = observed ? "true" : "false";
    fprintf(f, "\"ok\":true,\"read_only\":%s,\"same_project\":true,\"active_root\":\"%llx\","
               "\"target\":\"%s\",\"completed\":%s,\"requires_status_poll\":%s,"
               "\"verified\":%s,\"readback_observed\":%s,\"after\":",
            sent ? "false" : "true", static_cast<unsigned long long>(request.root),
            play ? "play" : "stop", completed ? "true" : "false", completed ? "false" : "true", seen, seen);
    if (observed) {
        fputc('{', f);
        emitNativeTransportState(f, state);
        fputc('}', f);
    } else {
        fputs("null", f);
    }
    fputc('}', f);
}
