#pragma once

#include <QDialog>
#include <widgets/base-container.h>

class QCheckBox;
class QSpinBox;
class QLineEdit;

namespace Ui {
  class PreferencesWindow;
}

class PreferencesWindow : public QDialog, BaseContainer {
Q_OBJECT

public:
  explicit PreferencesWindow(QWidget *parent = nullptr);
  ~PreferencesWindow();
  void setSpeedMode(bool is_high_speed);
  void setUpload(bool enable_upload);
  void setCanvasQuality(int canvas_quality);
  void setPathSort(int path_sort);

private:
  Ui::PreferencesWindow *ui;
  QCheckBox *mcp_enable_checkbox_ = nullptr;
  QSpinBox *mcp_port_spinbox_ = nullptr;
  QLineEdit *mcp_token_edit_ = nullptr;

  void setLanguageComboBox();
  void setSpeedOptimizationComboBox();
  void setShareComboBox();
  void setQualityComboBox();
  void setPathSortComboBox();
  void setTabWidget();
  void setupMcpTab();

Q_SIGNALS:
  void speedModeChanged(bool is_high_speed);
  void fontSizeChanged(int font_size);
  void privacyUpdate(bool enable_upload);
  void canvasQualityUpdate(int canvas_quality);
  void pathSortUpdate(int path_sort);
  void mcpSettingsChanged();
};
