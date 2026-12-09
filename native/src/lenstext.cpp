#include "lenstext.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QFont>
#include <QFontDatabase>
#include <QFontMetricsF>
#include <QHash>
#include <QLocale>
#include <QMutex>
#include <QPainter>
#include <QPainterPath>
#include <QRegularExpression>
#include <QTextLayout>

#include <cmath>

namespace {

// A font file is given to the font database once; its family is what QFont asks for.
QString familyOf(const QByteArray &font)
{
    static QMutex mutex;
    static QHash<QByteArray, QString> families;
    if (font.isEmpty())
        return {};
    const QByteArray key = QCryptographicHash::hash(font, QCryptographicHash::Sha1);
    QMutexLocker lock(&mutex);
    const auto found = families.constFind(key);
    if (found != families.constEnd())
        return *found;
    const int id = QFontDatabase::addApplicationFontFromData(font);
    const QStringList names = id >= 0 ? QFontDatabase::applicationFontFamilies(id) : QStringList();
    const QString family = names.isEmpty() ? QString() : names.first();
    families.insert(key, family);
    return family;
}

struct Line {
    QString text;
    double width = 0;
};

// The text in lines: at its own line breaks, and, when it wraps, at spaces so that no line is wider than `width`.
QList<Line> linesOf(const QString &text, const QFont &font, bool wrap, double width)
{
    QList<Line> lines;
    const QFontMetricsF metrics(font);
    for (const QString &paragraph : text.split('\n')) {
        if (!wrap || paragraph.isEmpty() || width <= 0) {
            lines.append({paragraph, metrics.horizontalAdvance(paragraph)});
            continue;
        }
        QTextLayout layout(paragraph, font);
        QTextOption option;
        option.setWrapMode(QTextOption::WordWrap);
        layout.setTextOption(option);
        layout.beginLayout();
        for (;;) {
            QTextLine line = layout.createLine();
            if (!line.isValid())
                break;
            line.setLineWidth(width);
            const QString part = paragraph.mid(line.textStart(), line.textLength()).trimmed();
            lines.append({part, metrics.horizontalAdvance(part)});
        }
        layout.endLayout();
    }
    return lines;
}

} // namespace

double lensTextPixelsPerSize(QSize frame)
{
    // A text's size counts points of a screen 375 points wide, the phone's, held upright: the
    // desktop's picture lies on its side, so its height stands in for that width.
    // Two captures of the original agree within a few percent: Lens 36472930876's hint line
    // ("LOOK FOR CAT OR DOG", size 20) is 216 pixels wide there and 224 here, and Lens
    // 59436170881's distance label is the same size in both.
    return frame.height() / 375.0 / 2.0;
}

QString lensTextFilled(const QString &text)
{
    if (!text.contains("{{"))
        return text;
    static const QRegularExpression name(QStringLiteral("\\{\\{\\s*([A-Za-z]+)\\s*\\}\\}"));
    const QDateTime now = QDateTime::currentDateTime();
    const QLocale locale;
    QString out;
    qsizetype at = 0;
    for (auto it = name.globalMatch(text); it.hasNext();) {
        const auto match = it.next();
        out += text.mid(at, match.capturedStart() - at);
        at = match.capturedEnd();
        const QString key = match.captured(1).toLower();
        if (key == "time")
            out += locale.toString(now.time(), QLocale::ShortFormat);
        else if (key == "date")
            out += locale.toString(now.date(), QLocale::LongFormat);
        else if (key == "dateshort")
            out += locale.toString(now.date(), QLocale::ShortFormat);
        else if (key == "day")
            out += locale.dayName(now.date().dayOfWeek());
        else if (key == "month")
            out += locale.monthName(now.date().month());
        else if (key == "year")
            out += QString::number(now.date().year());
        else if (key == "hours")
            out += now.toString("hh");
        else if (key == "minutes")
            out += now.toString("mm");
        else if (key == "seconds")
            out += now.toString("ss");
        // A user's name, city, weather and the like: the desktop has none to give.
    }
    return out + text.mid(at);
}

LensTextPicture drawLensText(const LensTextStyle &style, const QRectF &rect, QSize frame)
{
    LensTextPicture picture;
    const QString text = lensTextFilled(style.text);
    if (text.trimmed().isEmpty() || frame.isEmpty() || style.size <= 0)
        return picture;
    // The rectangle in pixels, y down.
    const QRectF box(QPointF((rect.left() + 1) / 2 * frame.width(), (1 - std::max(rect.top(), rect.bottom())) / 2 * frame.height()),
                     QSizeF(std::abs(rect.width()) / 2 * frame.width(), std::abs(rect.height()) / 2 * frame.height()));
    double pixels = style.size * lensTextPixelsPerSize(frame);
    const QString family = familyOf(style.font);
    const auto fontOf = [&](double px) {
        QFont font = family.isEmpty() ? QFont(QStringLiteral("sans-serif")) : QFont(family);
        font.setPixelSize(std::max(1, int(std::lround(px))));
        font.setLetterSpacing(QFont::AbsoluteSpacing, style.letterSpacing * px / 10);
        font.setHintingPreference(QFont::PreferNoHinting);
        return font;
    };
    const bool wrap = style.horizontalOverflow == 2;
    QFont font = fontOf(pixels);
    QList<Line> lines = linesOf(text, font, wrap, box.width());
    const auto extent = [&](double &width, double &height) {
        const QFontMetricsF metrics(font);
        width = 0;
        for (const Line &line : std::as_const(lines))
            width = std::max(width, line.width);
        height = metrics.lineSpacing() * lines.size();
    };
    double width = 0, height = 0;
    extent(width, height);
    // Shrink: smaller until it fits the rectangle, down to a fifth of its size.
    const bool shrinkWide = style.horizontalOverflow == 3, shrinkTall = style.verticalOverflow == 2;
    for (int step = 0; step < 40 && box.width() > 0 && box.height() > 0 &&
                       ((shrinkWide && width > box.width()) || (shrinkTall && height > box.height())) && pixels > style.size * lensTextPixelsPerSize(frame) / 5;
         ++step) {
        pixels *= 0.94;
        font = fontOf(pixels);
        lines = linesOf(text, font, wrap, box.width());
        extent(width, height);
    }
    const QFontMetricsF metrics(font);
    // The outline is at most a tenth of the letter's height; the shadow's offset counts the same.
    const double outline = style.outline ? std::clamp(style.outlineSize, 0.0, 1.0) * pixels * 0.1 : 0;
    const QPointF shadow = style.shadow ? QPointF(style.shadowOffset.x() * pixels * 0.1, -style.shadowOffset.y() * pixels * 0.1) : QPointF();
    const double pad = std::ceil(outline + std::max(std::abs(shadow.x()), std::abs(shadow.y())) + pixels * 0.15 + 2);

    // Where the block of lines sits against the rectangle.
    const double left = style.horizontalAlignment == 0 ? box.left() : style.horizontalAlignment == 2 ? box.right() - width : box.center().x() - width / 2;
    const double top = style.verticalAlignment == 2 ? box.top() : style.verticalAlignment == 0 ? box.bottom() - height : box.center().y() - height / 2;
    QRectF area(left - pad, top - pad, width + 2 * pad, height + 2 * pad);
    // Truncate: nothing shows outside the rectangle.
    QRectF clip;
    if (style.horizontalOverflow == 1 || style.verticalOverflow == 1) {
        clip = QRectF(style.horizontalOverflow == 1 ? box.left() : area.left(), style.verticalOverflow == 1 ? box.top() : area.top(),
                      style.horizontalOverflow == 1 ? box.width() : area.width(), style.verticalOverflow == 1 ? box.height() : area.height());
        area = area.intersected(clip.adjusted(-1, -1, 1, 1));
    }
    if (style.background)
        area = area.united(box);
    // Kept to a sane size: a text far larger than the picture is cut at four times the frame.
    area = area.intersected(QRectF(-1.5 * frame.width(), -1.5 * frame.height(), 4.0 * frame.width(), 4.0 * frame.height()));
    const QSize size(int(std::ceil(area.width())), int(std::ceil(area.height())));
    if (size.width() < 1 || size.height() < 1)
        return picture;

    QImage image(size, QImage::Format_RGBA8888_Premultiplied);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setRenderHint(QPainter::TextAntialiasing);
    painter.translate(-area.topLeft());
    if (style.background)
        painter.fillRect(box, style.backgroundColor);
    if (!clip.isNull())
        painter.setClipRect(clip);
    QPainterPath glyphs;
    for (qsizetype i = 0; i < lines.size(); ++i) {
        const Line &line = lines.at(i);
        const double x = style.horizontalAlignment == 0 ? left : style.horizontalAlignment == 2 ? left + width - line.width : left + (width - line.width) / 2;
        glyphs.addText(QPointF(x, top + metrics.lineSpacing() * i + metrics.ascent()), font, line.text);
    }
    if (style.shadow && style.shadowColor.alpha() > 0) {
        QPainterPath dropped = glyphs.translated(shadow);
        if (outline > 0)
            painter.strokePath(dropped, QPen(style.shadowColor, 2 * outline, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.fillPath(dropped, style.shadowColor);
    }
    if (outline > 0 && style.outlineColor.alpha() > 0)
        painter.strokePath(glyphs, QPen(style.outlineColor, 2 * outline, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    if (style.fill.alpha() > 0)
        painter.fillPath(glyphs, style.fill);
    painter.end();

    picture.image = image;
    // Back to clip coordinates, y up: QRectF's top() is the lower edge there.
    const double x0 = area.left() / frame.width() * 2 - 1, x1 = (area.left() + size.width()) / frame.width() * 2 - 1;
    const double yTop = 1 - area.top() / frame.height() * 2, yBottom = 1 - (area.top() + size.height()) / frame.height() * 2;
    picture.rect = QRectF(QPointF(x0, yBottom), QPointF(x1, yTop));
    return picture;
}
