#include "grbl_motion_controller.h"
#include <executor/executor.h>
#include <string>
#include <memory>
#include <numeric>
#include <QDebug>
#include <QMetaObject>
#include <QPointer>
#include <QThread>

GrblMotionController::GrblMotionController(QObject *parent)
  : MotionController{parent}
{

}

bool GrblMotionController::writeToPort(const QByteArray &data) {
  QSerialPort *port = port_;
  if (!port || !port->isOpen()) {
    return false;
  }
  if (QThread::currentThread() == port->thread()) {
    if (port->write(data) < 0) {
      qWarning() << "QSerialPort::write failed:" << port->error() << port->errorString();
      return false;
    }
    return true;
  }
  QPointer<QSerialPort> safe_port(port);
  QMetaObject::invokeMethod(
      port,
      [safe_port, data]() {
        if (safe_port && safe_port->isOpen()) {
          if (safe_port->write(data) < 0) {
            qWarning() << "QSerialPort::write failed:" << safe_port->error() << safe_port->errorString();
          }
        }
      },
      Qt::QueuedConnection);
  return true;
}

/**
 * @brief Send the cmd_packet immediately
 *        
 * @param executor cmd sender (cmd source)
 * @param cmd_packet 
 * @return true if cmd_packet is sent
 * @return false if port is busy or buffer is full
 */
MotionController::CmdSendResult GrblMotionController::sendCmdPacket(QPointer<Executor> executor, QString cmd_packet) {
  size_t newline_cnt = cmd_packet.count(QChar('\n'));
  if (newline_cnt > 1) {
    // TODO: return other value to tell apart from buffer full?
    return CmdSendResult::kInvalid;
  }

  // Special handling for control command
  if (newline_cnt == 0) { // No "ok" or "error" expected
  //if (cmd_packet.size() == 1 && 
  //    (cmd_packet.at(0) == '?' || cmd_packet.at(0) == '!' || cmd_packet.at(0) == '~' || cmd_packet.at(0) > 0x7f )) {
    // NOTE: Ctrl cmd is handled immediately so it won't occupy cmd buffer.
    //       Thus, no need to consider cmd_in_buf
    std::lock_guard<std::mutex> lk(port_tx_mutex_);
    try {
      #ifdef CUSTOM_SERIAL_PORT_LIB
      int result = port_->write(cmd_packet);
      if (result < 0) {
      #else
      if (!writeToPort(cmd_packet.toUtf8())) {
      #endif
        qInfo() << "port_->write failed";
        return CmdSendResult::kFail;
      }
      qInfo() << "SND>" << cmd_packet;
      Q_EMIT MotionController::cmdSent(cmd_packet);
    } catch(...) {
      return CmdSendResult::kFail;
    }
    return CmdSendResult::kOk;
  }

  // Normal handling line of command, consider the available buffer space at first
  // newline_cnt == 1, expect an "ok" or "error" resp
  QString cleaned = cmd_packet;
  const qsizetype comment_pos = cleaned.indexOf(';');
  if (comment_pos >= 0) {
    cleaned.truncate(comment_pos);
  }
  cleaned = cleaned.trimmed();
  if (cleaned.isEmpty()) {
    return CmdSendResult::kSkipped;
  }
  const QString tx_packet = cleaned + '\n';

  std::unique_lock<std::mutex> lk(port_tx_mutex_, std::try_to_lock);
  if (!lk.owns_lock()) {
      // mutex wasn't locked. Handle it.
      return CmdSendResult::kBusy;
  }

  const QByteArray payload = tx_packet.toUtf8();
  {
    std::lock_guard<std::mutex> qlk(queue_mutex_);
    if (static_cast<size_t>(payload.size()) > cbuf_space_) {
      qWarning() << "GRBL command exceeds RX buffer (" << payload.size() << ">" << cbuf_space_ << "):" << cleaned;
      return CmdSendResult::kInvalid;
    }
    if (cbuf_space_ < cbuf_occupied_ + static_cast<size_t>(payload.size())) {
      return CmdSendResult::kBusy;
    }
    if (!port_ || !port_->isOpen()) {
      return CmdSendResult::kFail;
    }
    cbuf_occupied_ += static_cast<size_t>(payload.size());
    cmd_size_buf_.push_back(static_cast<size_t>(payload.size()));
    enqueueCmdExecutor(executor);
  }
  #ifdef CUSTOM_SERIAL_PORT_LIB
  int result = port_->write(tx_packet);
  if (result < 0) {
  #else
  if (!writeToPort(payload)) {
  #endif
    std::lock_guard<std::mutex> qlk(queue_mutex_);
    if (!cmd_size_buf_.isEmpty()) {
      cmd_size_buf_.pop_back();
    }
    cbuf_occupied_ = std::accumulate(cmd_size_buf_.begin(), cmd_size_buf_.end(), static_cast<size_t>(0));
    if (!cmd_executor_queue_.isEmpty()) {
      cmd_executor_queue_.pop_back();
    }
    return CmdSendResult::kFail;
  }
  qInfo() << "SND: " << tx_packet;
  Q_EMIT MotionController::cmdSent(tx_packet);

  return CmdSendResult::kOk;
}

/**
 * @brief Handle response from GRBL board
 * 
 * @param resp 
 */
void GrblMotionController::respReceived(QString resp) {
  // TODO: Handle the case that the resp isn't a complete line or contains multiple lines
  //       Manually split resp here

  // Handle single line of resp
  //    "ok", "error", 
  //    "<....>", 
  //    "[MSG:...]", "[DEBUG:...]", "[FLUX:...]", ...
  qInfo() << "RECV<" << resp;
  Q_EMIT MotionController::respRcvd(resp);
  
  resp = resp.trimmed();
  if (resp.contains(QString{"ok"}) || resp.contains(QString{"error"})) {
    int result_code = 0; 
    if (resp.contains("error")) {
      result_code = 1;// TODO: To be parsed from resp
      //error_count += 1;
    }
    QPointer<Executor> finished_executor;
    size_t occupied = 0;
    {
      std::lock_guard<std::mutex> qlk(queue_mutex_);
      if (!cmd_size_buf_.isEmpty()){
        cmd_size_buf_.pop_front(); //  Delete the block character count corresponding to the last 'ok'
      }
      cbuf_occupied_ = std::accumulate(cmd_size_buf_.begin(), cmd_size_buf_.end(), static_cast<size_t>(0));
      occupied = cbuf_occupied_;
      if (!cmd_executor_queue_.isEmpty()) {
        finished_executor = cmd_executor_queue_.at(0);
        dequeueCmdExecutor();
      }
    }
    if (!finished_executor.isNull()) {
      finished_executor->handleCmdFinish(result_code);
    }
    qInfo() << "cbuf_occupied: " << occupied;
  } else if (resp.startsWith("<")) {
    MotionControllerState old_state = state_;
    QRegularExpressionMatch match = rt_status_expr.match(resp);
    if (match.hasMatch()) {
      MotionControllerState new_state;
      if (match.captured("state").startsWith("Run") || 
          match.captured("state").startsWith("Jog") ||
          match.captured("state").startsWith("Home")) {
        new_state = MotionControllerState::kRun;
      } else if (match.captured("state").startsWith("Idle")) {
        new_state = MotionControllerState::kIdle;
      } else if (match.captured("state").startsWith("Alarm")) {
        new_state = MotionControllerState::kAlarm;
      } else if (match.captured("state").startsWith("Hold") || 
          match.captured("state").startsWith("Door")) {
        new_state = MotionControllerState::kPaused;
      } else if (match.captured("state").startsWith("Check")) {
        new_state = MotionControllerState::kCheck;
      } else if (match.captured("state").startsWith("Sleep")) {
        new_state = MotionControllerState::kSleep;
      } else {
        new_state = MotionControllerState::kUnknown;
      }
      auto res = std::make_shared<bool>();
      x_pos_ = match.captured("x_pos").toFloat(res.get());
      if (*res != true) {
        x_pos_ = 0;
      }
      y_pos_ = match.captured("y_pos").toFloat(res.get());
      if (*res != true) {
        y_pos_ = 0;
      }
      z_pos_ = match.captured("z_pos").toFloat(res.get());
      if (*res != true) {
        z_pos_ = 0;
      }
      qInfo() << match.captured("state");
      //qInfo() << match.captured("pos_type");
      //qInfo() << "(" << x_pos_ << ", " << y_pos_ << ", " << z_pos_ << ")";
      setState(new_state);
      Q_EMIT MotionController::statusUpdate(state_, x_pos_, y_pos_, z_pos_);
    }
  } else if (resp.startsWith("Grbl")) {
    // A reset occurred
    {
      std::lock_guard<std::mutex> qlk(queue_mutex_);
      cmd_executor_queue_.clear();
      cmd_size_buf_.clear();
      cbuf_occupied_ = 0;
    }
    x_pos_ = y_pos_ = z_pos_ = 0;

    Q_EMIT MotionController::resetDetected();
    // TODO: Parse Grbl version info
  } else if (resp.startsWith("[MSG:")) {
    // TODO: Handle Grbl msg immediately
    if (resp.contains("Reset to continue")) {
      sendCmdPacket(nullptr, "\x18");
    } else if (resp.contains("'$H'|'$X' to unlock")) {
      sendCmdPacket(nullptr, "$X\n");
    } else if (resp.contains("Pgm End")) {
      // TODO:
    } else if (resp.contains("Restoring defaults")) {
      // TODO:
    } else if (resp.contains("Sleeping")) {
      // TODO:
    } else if (resp.contains("Check Door")) {
      Q_EMIT MotionController::notif(tr("NOTICE"), tr("Please check machine door."));
    } else if (resp.contains("Check Bottom")) {
      Q_EMIT MotionController::notif(tr("NOTICE"), tr("Please check machine bottom."));
    }
  } else if (resp.startsWith("ALARM:")) {
    MotionControllerState old_state = state_;
    qInfo() << "Alarm detected";
    QString subString = resp.mid(strlen("ALARM:"));
    int code = subString.toInt();
    if (code >= static_cast<int>(AlarmCode::kMin) &&
        code <= static_cast<int>(AlarmCode::kMax) && 
        code != static_cast<int>(AlarmCode::kAbortCycle) &&
        code != static_cast<int>(AlarmCode::kHomingFailReset)) {
      // NOTE: No need to show message dialog when abort during cycle
      Q_EMIT MotionController::notif(tr("Alarm: ") + QString::number(code), getAlarmMsg(static_cast<AlarmCode>(code)));
    } else {
      // Unknown alarm code
    }
    setState(MotionControllerState::kAlarm);
    Q_EMIT MotionController::statusUpdate(state_, x_pos_, y_pos_, z_pos_);
  } else if (resp.startsWith("[VER:")) {
    // TODO: Parse grbl version
  } else if (resp.startsWith("[OPT:")) {
    // Format: [OPT:<codes>,<block_buf>,<rx_buf>]
    QString inner = resp.mid(5);
    if (inner.endsWith(']')) {
      inner.chop(1);
    }
    const QStringList parts = inner.split(',');
    if (parts.size() >= 3) {
      bool ok_rx = false;
      const int rx_buf = parts.at(2).trimmed().toInt(&ok_rx);
      if (ok_rx && rx_buf >= 64 && rx_buf <= 1024) {
        std::lock_guard<std::mutex> qlk(queue_mutex_);
        // Reserve a small safety margin below the controller's hardware RX buffer
        cbuf_space_ = static_cast<size_t>(rx_buf - 16);
        qInfo() << "GRBL RX buffer space updated to" << cbuf_space_ << "(OPT rx_buf =" << rx_buf << ")";
      }
    }
  } else if (resp.startsWith("FLUX")) {
    // e.g. FLUX Lazervida:0.1.2 Ready!
    // TODO: Parse FLUX machine model and fw version
  } else if (resp.startsWith("[FLUX:")) {
    // TODO: Handle [FLUX: ...]
    // Handle FLUX's dedicated responses:
    if (resp.contains("act")) {
      Q_EMIT MotionController::notif(tr("NOTICE"), tr("Machine is paused by drop or collision."));
    } else if (resp.contains("tilt")) {
      Q_EMIT MotionController::notif(tr("NOTICE"), tr("Machine is paused by tilt."));
    }
    // * [FLUX: act]
    // * [FLUX: tilt]
  } 

}

QString GrblMotionController::getAlarmMsg(AlarmCode code) {
  switch (code) {
    case AlarmCode::kHardLimit:
      return tr("Hard limit");
    case AlarmCode::kSoftLimit:
      return tr("Soft limit");
    case AlarmCode::kAbortCycle:
      return tr("Abort during cycle");
    case AlarmCode::kProbeFailInitial:
      return tr("Probe fail");
    case AlarmCode::kProbeFailContact:
      return tr("Probe fail");
    case AlarmCode::kHomingFailReset:
      return tr("Homing fail");
    case AlarmCode::kHomingFailDoor:
      return tr("Homing fail");
    case AlarmCode::kHomingFailPullOff:
      return tr("Homing fail");
    case AlarmCode::kHomingFailApproach:
      return tr("Homing fail");
    case AlarmCode::kHomingFailDualApproach:
      return tr("Homing fail");
    default:
      return "Unknown alarm";
  }
}

bool GrblMotionController::detachPort() {
  if (port_ && port_->isOpen()) {
    port_->close();
    port_ = nullptr;
    Q_EMIT disconnected();
    return true;
  }
  return false;
}

bool GrblMotionController::resetState() {
  qInfo() << "GrblMotionController::resetState()";
  switch (getState()) {
    case MotionControllerState::kIdle:
      return true;
    case MotionControllerState::kRun:
    case MotionControllerState::kPaused:
      return false;
    case MotionControllerState::kAlarm:
      this->setState(MotionControllerState::kIdle);
      return true;
    case MotionControllerState::kSleep:
      this->setState(MotionControllerState::kIdle);
      return true;
    case MotionControllerState::kUnknown:
    case MotionControllerState::kQuit:
      return false;
  }
  return false;
}

MotionController::CmdSendResult GrblMotionController::stop() {
  qWarning() << "GrblMotionController::stop() is not implemented";
  return CmdSendResult::kFail;
}