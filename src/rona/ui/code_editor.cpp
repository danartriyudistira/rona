#include "rona/ui/code_editor.h"

#include <QEvent>
#include <QFontDatabase>
#include <QFontMetricsF>
#include <QKeyEvent>
#include <QPainter>
#include <QRegularExpression>
#include <QSyntaxHighlighter>
#include <QTextBlock>
#include <QTextCharFormat>

#include <vector>
#include "rona/ui/theme.h"

namespace rona::ui {
namespace {

QFont codeFont() {
    // System fixed font: Cascadia Mono/Menlo/SF Mono depending on the platform, never a
    // missing Windows-only family (Qt logs an alias-population warning for those).
    QFont font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    font.setStyleHint(QFont::Monospace);
    font.setFixedPitch(true);
    font.setPixelSize(12);
    return font;
}

/// Line-number gutter: a plain child widget painted from the editor.
class LineNumberArea final : public QWidget {
public:
    explicit LineNumberArea(CodeEditor* editor) : QWidget(editor), editor_(editor) {}
    QSize sizeHint() const override { return QSize(editor_->lineNumberWidth(), 0); }

protected:
    void paintEvent(QPaintEvent* event) override { editor_->paintLineNumbers(event); }

private:
    CodeEditor* editor_;
};

class Highlighter final : public QSyntaxHighlighter {
public:
    Highlighter(QTextDocument* document, CodeLanguage language)
        : QSyntaxHighlighter(document), language_(language) {
        build();
    }

    void refreshColors() {
        rules_.clear();
        build();
        rehighlight();
    }

protected:
    void highlightBlock(const QString& text) override {
        for (const Rule& rule : rules_) {
            auto match = rule.pattern.globalMatch(text);
            while (match.hasNext()) {
                const QRegularExpressionMatch found = match.next();
                setFormat(found.capturedStart(), found.capturedLength(), rule.format);
            }
        }
        // Multi-line comments (or HTML comments), tracked across block states.
        int state = previousBlockState() == 1 ? 1 : 0;
        int start = state == 1 ? 0 : text.indexOf(open_);
        while (start >= 0) {
            const int end = text.indexOf(close_, start + (state == 1 ? 0 : open_.size()));
            if (end < 0) {
                setFormat(start, text.length() - start, comment_);
                setCurrentBlockState(1);
                return;
            }
            setFormat(start, end - start + close_.size(), comment_);
            start = text.indexOf(open_, end + close_.size());
            state = 0;
        }
        setCurrentBlockState(state);
    }

private:
    struct Rule {
        QRegularExpression pattern;
        QTextCharFormat format;
    };

    QTextCharFormat make(const char* color, bool bold = false, bool italic = false) {
        QTextCharFormat format;
        format.setForeground(ui::themedColor(color));
        if (bold) format.setFontWeight(QFont::DemiBold);
        format.setFontItalic(italic);
        return format;
    }

    void add(const QString& pattern, const QTextCharFormat& format) {
        Rule rule{QRegularExpression(pattern), format};
        rule.pattern.setPatternOptions(QRegularExpression::MultilineOption);
        rules_.push_back(rule);
    }

    void build() {
        const QTextCharFormat keyword = make("#FF7AB6", true);
        const QTextCharFormat tag = make("#7EE0C8", true);
        const QTextCharFormat attribute = make("#C9B6FF");
        const QTextCharFormat string = make("#FFD479");
        const QTextCharFormat number = make("#A5D6FF");
        const QTextCharFormat property = make("#80FFD2");
        const QTextCharFormat atRule = make("#FF9F5A");
        comment_ = make("#5F6B66", false, true);

        switch (language_) {
            case CodeLanguage::Html:
                open_ = "<!--";
                close_ = "-->";
                add("</?[A-Za-z][\\w:-]*", tag);
                add("[A-Za-z-]+(?=\\s*=)", attribute);
                add("\"[^\"]*\"|'[^']*'", string);
                add("&[a-zA-Z#0-9]+;", number);
                break;
            case CodeLanguage::Css:
                open_ = "/*";
                close_ = "*/";
                add("@[a-zA-Z-]+", atRule);
                add("[.#]?[A-Za-z-]+(?=[^{}]*\\{)", tag);
                add("[-A-Za-z]+(?=\\s*:)", property);
                add("#[0-9a-fA-F]{3,8}\\b", string);
                add("\\b[0-9.]+(px|em|rem|%|vh|vw|s|ms|deg|fr)?\\b", number);
                add("\"[^\"]*\"|'[^']*'", string);
                break;
            case CodeLanguage::Js: {
                open_ = "/*";
                close_ = "*/";
                static const char* kKeywords[] = {
                    "function", "return", "const", "let", "var", "if", "else", "for",
                    "while",  "new",    "class", "this", "true", "false", "null",
                    "undefined", "typeof", "await", "async", "import", "export", "in",
                    "of",     "switch", "case",  "break", "continue", "try", "catch",
                    "throw",  "delete", "do",    "instanceof", "void", "yield"};
                QString keywords;
                for (const char* word : kKeywords) {
                    if (!keywords.isEmpty()) keywords += '|';
                    keywords += QString::fromLatin1(word);
                }
                add("\\b(" + keywords + ")\\b", keyword);
                add("\"[^\"]*\"|'[^']*'|`[^`]*`", string);
                add("\\b[0-9]+(\\.[0-9]+)?\\b", number);
                add("//[^\n]*", comment_);
                break;
            }
        }
    }

    CodeLanguage language_;
    std::vector<Rule> rules_;
    QString open_;
    QString close_;
    QTextCharFormat comment_;
};

} // namespace

CodeEditor::CodeEditor(CodeLanguage language, QWidget* parent)
    : QPlainTextEdit(parent), language_(language) {
    setFont(codeFont());
    setLineWrapMode(QPlainTextEdit::NoWrap);
    setTabStopDistance(QFontMetricsF(font()).horizontalAdvance(QLatin1Char(' ')) * 2.0);
    ui::applyStoredStyle(this, QStringLiteral(
        "QPlainTextEdit{background:#0E1012;color:#D8DEE2;border:1px solid #2A2E32;"
        "selection-background-color:#2A4A47;selection-color:#E8FFF8;}"
        "QScrollBar:vertical{background:#111315;width:10px;}"
        "QScrollBar::handle:vertical{background:#33383D;border-radius:5px;min-height:20px;}"
        "QScrollBar:horizontal{background:#111315;height:10px;}"
        "QScrollBar::handle:horizontal{background:#33383D;border-radius:5px;min-width:20px;}"));
    numbers_ = new LineNumberArea(this);
    highlighter_ = new Highlighter(document(), language_);

    connect(this, &QPlainTextEdit::blockCountChanged, this,
            [this](int) { updateLineNumberWidth(); });
    connect(this, &QPlainTextEdit::updateRequest, this, &CodeEditor::updateLineNumberArea);
    connect(this, &QPlainTextEdit::cursorPositionChanged, this, [this] {
        if (!numbers_) return;
        numbers_->update();
    });
    updateLineNumberWidth();
    // Start at the top-left; setPlainText can otherwise leave the view scrolled.
    moveCursor(QTextCursor::Start);
}

int CodeEditor::lineNumberWidth() const {
    int digits = 1;
    for (int count = blockCount(); count >= 10; count /= 10) ++digits;
    return 10 + QFontMetrics(font()).horizontalAdvance(QLatin1Char('9')) * digits;
}

void CodeEditor::updateLineNumberWidth() {
    if (!numbers_) return;
    setViewportMargins(lineNumberWidth(), 0, 0, 0);
    numbers_->setGeometry(QRect(contentsRect().left(), contentsRect().top(),
                                lineNumberWidth(), contentsRect().height()));
}

void CodeEditor::updateLineNumberArea(const QRect& rect, int dy) {
    if (!numbers_) return;
    if (dy != 0)
        numbers_->scroll(0, dy);
    else
        numbers_->update(0, rect.y(), numbers_->width(), rect.height());
    if (rect.contains(viewport()->rect())) updateLineNumberWidth();
}

void CodeEditor::resizeEvent(QResizeEvent* event) {
    QPlainTextEdit::resizeEvent(event);
    updateLineNumberWidth();
}

void CodeEditor::paintLineNumbers(QPaintEvent* event) {
    if (!numbers_) return;
    QPainter painter(numbers_);
    painter.fillRect(event->rect(), ui::themedColor("#141719"));
    painter.setFont(font());
    painter.setPen(ui::themedColor("#4E5A5F"));

    QTextBlock block = firstVisibleBlock();
    int number = block.blockNumber() + 1;
    int top = static_cast<int>(blockBoundingGeometry(block).translated(contentOffset()).top());
    const int bottom = top + static_cast<int>(blockBoundingRect(block).height());
    const int current = textCursor().blockNumber() + 1;
    while (block.isValid() && top <= event->rect().bottom()) {
        if (block.isVisible() && bottom >= event->rect().top()) {
            painter.setPen(ui::themedColor(QColor(number == current ? "#CFE9E2" : "#4E5A5F")));
            painter.drawText(0, top, numbers_->width() - 6,
                             fontMetrics().height(), Qt::AlignRight, QString::number(number));
        }
        block = block.next();
        top = bottom;
        number = block.blockNumber() + 1;
    }
}

void CodeEditor::changeEvent(QEvent* event) {
    QPlainTextEdit::changeEvent(event);
    if (event && (event->type() == QEvent::StyleChange || event->type() == QEvent::PaletteChange) &&
        highlighter_) {
        static_cast<Highlighter*>(highlighter_)->refreshColors();
    }
}

void CodeEditor::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Backtab ||
        (event->key() == Qt::Key_Tab && (event->modifiers() & Qt::ShiftModifier))) {
        // Remove up to two leading spaces from the current line.
        QTextCursor cursor = textCursor();
        cursor.movePosition(QTextCursor::StartOfLine);
        const QString line = cursor.block().text();
        int strip = 0;
        while (strip < 2 && strip < line.size() && line[strip] == QLatin1Char(' ')) ++strip;
        for (int i = 0; i < strip; ++i) cursor.deleteChar();
        return;
    }
    if (event->key() == Qt::Key_Tab) {
        insertPlainText(QStringLiteral("  "));
        return;
    }
    if ((event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) &&
        (event->modifiers() & Qt::ControlModifier)) {
        emit runRequested();
        return;
    }
    QPlainTextEdit::keyPressEvent(event);
}

} // namespace rona::ui
