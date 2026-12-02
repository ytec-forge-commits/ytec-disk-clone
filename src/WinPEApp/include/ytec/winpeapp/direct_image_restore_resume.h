#pragma once

#include "ytec/restoreresume/controller.h"
#include "ytec/winpeapp/direct_image_restore.h"

namespace ytec::winpeapp {

using restoreresume::DirectImageRestoreResumeAction;
using restoreresume::DirectImageRestoreResumeOutcomeKind;
using restoreresume::DirectImageRestoreResumeStorageProof;
using restoreresume::DirectImageRestoreTargetResumeState;
using restoreresume::DirectImageRestoreResumeEvidence;
using restoreresume::DirectImageRestoreResumeCursor;
using restoreresume::DirectImageRestoreChunkReadbackCommit;
using restoreresume::DirectImageRestoreResumePhaseCommit;
using restoreresume::DirectImageRestoreResumeTransferReport;
using restoreresume::DirectImageRestoreResumeStorageProbe;
using restoreresume::DirectImageRestoreResumeEvidenceProbe;
using restoreresume::DirectImageRestoreResumeTransferExecutor;
using restoreresume::DirectImageRestoreResumeDependencies;
using restoreresume::DirectImageRestoreResumeCommand;
using restoreresume::DirectImageRestoreResumeOutcome;
using restoreresume::format_direct_image_restore_resume_startup_review_v1;
using restoreresume::control_direct_image_restore_resume_v1;

}  // namespace ytec::winpeapp
