// dnn-dump MODEL.dnn CROP.png OUTDIR [NAME=v,v,...]: runs a model on a picture (scaled to its input, RGB 0..255)
// and writes every output as OUTDIR/<name>.f32 (channels, height, width as int32, then floats).
#include "dnnmodel.h"
#include <QFile>
#include <QImage>
#include <QElapsedTimer>
#include <cstdio>
int main(int argc, char **argv)
{
    if (argc < 4)
        return 2;
    QFile file(argv[1]);
    if (!file.open(QIODevice::ReadOnly))
        return 2;
    dnn::Model model;
    QString error;
    if (!dnn::readModel(file.readAll(), model, error)) {
        fprintf(stderr, "%s\n", qPrintable(error));
        return 1;
    }
    const QImage picture = QImage(argv[2]).convertToFormat(QImage::Format_RGB888).scaled(model.width, model.height, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    dnn::Tensor in, out;
    in.shape(model.channels, model.height, model.width);
    for (int y = 0; y < model.height; ++y)
        for (int x = 0; x < model.width; ++x)
            for (int c = 0; c < model.channels; ++c)
                in.plane(c)[size_t(y) * model.width + x] = picture.constScanLine(y)[3 * x + c];
    QHash<QByteArray, dnn::Tensor> extras, others;
    for (const dnn::Model::Extra &extra : model.extras) {
        dnn::Tensor value;
        value.shape(extra.channels, extra.height, extra.width);
        for (int i = 4; i < argc; ++i) {
            const QByteArray arg(argv[i]);
            if (arg.startsWith(extra.name + "=")) {
                const QList<QByteArray> parts = arg.mid(extra.name.size() + 1).split(',');
                for (qsizetype k = 0; k < parts.size() && size_t(k) < value.values.size(); ++k)
                    value.values[size_t(k)] = parts[k].toFloat();
            }
        }
        fprintf(stderr, "extra %s %dx%dx%d\n", extra.name.constData(), extra.channels, extra.height, extra.width);
        extras.insert(extra.name, value);
    }
    QElapsedTimer timer;
    timer.start();
    if (!dnn::run(model, in, out, error, extras, &others)) {
        fprintf(stderr, "%s\n", qPrintable(error));
        return 1;
    }
    fprintf(stderr, "%lld ms\n", timer.elapsed());
    others.insert(model.output, out);
    for (auto it = others.constBegin(); it != others.constEnd(); ++it) {
        QFile to(QString::fromLocal8Bit(argv[3]) + "/" + QString::fromLatin1(it.key()) + ".f32");
        if (!to.open(QIODevice::WriteOnly))
            return 2;
        const qint32 shape[3] = {it->channels, it->height, it->width};
        to.write(reinterpret_cast<const char *>(shape), sizeof shape);
        to.write(reinterpret_cast<const char *>(it->values.data()), qint64(it->values.size() * sizeof(float)));
        fprintf(stderr, "%s %dx%dx%d\n", it.key().constData(), it->channels, it->height, it->width);
    }
    return 0;
}
