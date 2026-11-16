#pragma once

#include <QMainWindow>
#include <memory>

namespace ErbBlocks {

class EditorWindow : public QMainWindow {
public:
    explicit EditorWindow(QWidget *parent = nullptr);
    ~EditorWindow() override;
    bool loadFile(const QString &path);

protected:
    void closeEvent(QCloseEvent *event) override;

private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

} // namespace ErbBlocks
