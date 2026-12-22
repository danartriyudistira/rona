#pragma once

#include <QPlainTextEdit>

class QEvent;
class QKeyEvent;
class QResizeEvent;

class QSyntaxHighlighter;

namespace rona::ui {

enum class CodeLanguage { Html, Css, Js };

/// Monospace source editor with a line-number gutter and a two-space Tab. Used by the
/// Website source's CodePen-style dialog; deliberately dependency free (no editor library).
class CodeEditor : public QPlainTextEdit {
    Q_OBJECT

public:
    explicit CodeEditor(CodeLanguage language, QWidget* parent = nullptr);
    CodeLanguage language() const { return language_; }

    int lineNumberWidth() const;
    void paintLineNumbers(QPaintEvent* event);

signals:
    void runRequested();

protected:
    void resizeEvent(QResizeEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void changeEvent(QEvent* event) override;

private:
    void updateLineNumberWidth();
    void updateLineNumberArea(const QRect& rect, int dy);

    CodeLanguage language_;
    QWidget* numbers_ = nullptr;
    QSyntaxHighlighter* highlighter_ = nullptr;
};

} // namespace rona::ui
