// Called only from the serialized host UI mailbox thread, before non-status dispatch.

static void synchronizeExistingEventReceiptProject(){

    auto project=currentProjectOwned();

    uintptr_t identity=(uintptr_t)project;
    // build 55: the old project may be closed -> its references are abandoned. Build 56 (R94): when the identity changed
    // but the previous project is still in a complete fresh open-project list (the user only switched), the dropped
    // receipts release normally; abandon only when it is gone or the list cannot be read.
    static uintptr_t previousIdentity=0;
    const bool identityChanged=identity!=previousIdentity;
    const bool previousGone=identityChanged&&previousIdentity&&!(bridgeHostRootOpenHook()&&bridgeHostRootOpenHook()(previousIdentity));
    previousIdentity=identity;
    { BridgeHostAbandonScope abandonOldProject("project_identity_changed", previousGone);
    tnOnProjectIdentityChanged(identity);
    partSplitProjectChanged(identity);
    partGlueProjectChanged(identity);
    trackRemoveProjectChanged(identity);
    trackFolderProjectChanged(identity);
    midiPartCreateProjectChanged(identity);
    midiPartDeleteProjectChanged(identity);
    trackSelectionProjectChanged(identity);
    partStretchBatchProjectChanged(identity);
    partStretchContentProjectChanged(identity);
    quantizeContentProjectChanged(identity);
    pianoTimeProjectChanged(identity);
    pianoInspectorLengthProjectChanged(identity);
    pianoInspectorTransposeProjectChanged(identity);
    pianoSelectionActionsProjectChanged(identity);

    if(formalEditorSelectionReceipt&&(uintptr_t)formalEditorSelectionReceipt->project!=identity)clearFormalEditorSelectionReceipt();

    normalLeftReceiptOnProjectIdentityChanged(identity);
    part_geometry::receiptOnProjectIdentityChanged(identity);
    audio_event_geometry::changed(identity);

    partLengthReceiptOnProjectIdentityChanged(identity);

    existingPartInsertReceiptOnProjectIdentityChanged(identity);

    existingDeleteOnProjectIdentityChanged(identity);

    automationPointReceiptOnProjectIdentityChanged(identity);
    }

    if(project)project->release();

}

