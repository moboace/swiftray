#include "machine_setup_executor.h"
#include "operation_cmd/grbl_cmd.h"
#include "operation_cmd/gcode_cmd.h"
#include <QDebug>

MachineSetupExecutor::MachineSetupExecutor(QObject *parent)
  : Executor{parent}
{
  qInfo() << this << "created";
}

void MachineSetupExecutor::exec() {
  {
    std::lock_guard<std::mutex> lk(cmd_mutex_);
    if (this->finished_) {
      exec_wait = 1000;
      return;
    }
  }
  if (motion_controller_.isNull()) {
    handleStopped();
    exec_wait = 1000;
    return;
  }

  // Setup procedure:
  //   "\x18": soft reset first
  //         get machine brand and version info
  //   "$#": gcode parameters
  //   "$G": gcode parser state
  //   "$$": settings
  //   "$I": build info
  //   "$X": unlock immediately
  std::shared_ptr<OperationCmd> current_cmd;
  qsizetype pending_count = 0;
  bool emit_finished = false;
  {
    std::lock_guard<std::mutex> lk(cmd_mutex_);
    if (pending_cmd_.isEmpty()) {
      if (cmd_in_progress_.isEmpty()) {
        if (!this->finished_) {
          this->finished_ = true;
          emit_finished = true;
        }
        exec_wait = 1000;
      } else {
        exec_wait = 20;
      }
    } else {
      pending_count = pending_cmd_.size();
      current_cmd = pending_cmd_.first();
      // Move to in-progress before execute() so a fast response on the main
      // thread cannot invoke handleCmdFinish() before the command is tracked.
      pending_cmd_.pop_front();
      cmd_in_progress_.push_back(current_cmd);
    }
  }

  if (emit_finished) {
    Q_EMIT Executor::finished();
    return;
  }
  if (!current_cmd) {
    return; // Skip if no pending command
  }

  qInfo() << "MachineSetupExecutor exec(), pending command" << pending_count;
  OperationCmd::ExecStatus exec_status = current_cmd->execute(this, motion_controller_);
  if (exec_status == OperationCmd::ExecStatus::kProcessing) {
    return;
  }

  std::lock_guard<std::mutex> lk(cmd_mutex_);
  cmd_in_progress_.removeOne(current_cmd);
  if (exec_status == OperationCmd::ExecStatus::kIdle) {
    // retry later
    pending_cmd_.push_front(current_cmd);
    exec_wait = 20;
  } else { // Finish immediately: ok or error (e.g. soft reset "\x18")
    if (!pending_cmd_.isEmpty()) {
      // Allow GRBL to emit its startup banner before queuing the next command ($I)
      exec_wait = 300;
    }
  }
}

void MachineSetupExecutor::handleStopped() {
  std::lock_guard<std::mutex> lk(cmd_mutex_);
  pending_cmd_.clear();
  cmd_in_progress_.clear();
}

/**
 * @brief Called by motion controller
 * 
 * @param result_code 
 */
void MachineSetupExecutor::handleCmdFinish(int result_code) {
  std::shared_ptr<OperationCmd> cmd;
  {
    std::lock_guard<std::mutex> lk(cmd_mutex_);
    if (!cmd_in_progress_.isEmpty()) {
      cmd = cmd_in_progress_.first();
      cmd_in_progress_.pop_front();
    }
  }
  if (cmd) {
    if (result_code == 0) {
      cmd->succeed();
    } else {
      cmd->fail();
    }
  }
  return ;
}

void MachineSetupExecutor::attachMotionController(QPointer<MotionController> motion_controller) {
  {
    std::lock_guard<std::mutex> lk(cmd_mutex_);
    pending_cmd_.clear();
    cmd_in_progress_.clear();
    this->finished_ = false;
  }
  Executor::attachMotionController(motion_controller);
  std::lock_guard<std::mutex> lk(cmd_mutex_);
  this->pending_cmd_.clear();
  // Append commands to be executed base on motion controller type
  if (motion_controller->type() != "BSL") {
    // Force a soft reset at the start of machine setup
    this->pending_cmd_.push_back(GrblCmdFactory::createGrblCmd(GrblCmdFactory::CmdType::kCtrlReset));
    this->pending_cmd_.push_back(GrblCmdFactory::createGrblCmd(GrblCmdFactory::CmdType::kSysBuildInfo));
    exec_wait = 100;
  } else {
    auto cmd = std::make_shared<GCodeCmd>("M99");
    this->pending_cmd_.push_back(cmd);
    exec_wait = 10;
  }
}