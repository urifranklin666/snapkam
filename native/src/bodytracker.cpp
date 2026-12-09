#include "bodytracker.h"

#include <QSize>
#include <QtEndian>

#include <cstring>

const char *BodyPose::name(int joint)
{
    static const char *const names[33] = {
        "Nose", "LeftEyeInner", "LeftEye", "LeftEyeOuter", "RightEyeInner", "RightEye", "RightEyeOuter",
        "LeftEar", "RightEar", "MouthLeft", "MouthRight", "LeftShoulder", "RightShoulder", "LeftElbow",
        "RightElbow", "LeftWrist", "RightWrist", "LeftPinky", "RightPinky", "LeftIndex", "RightIndex",
        "LeftThumb", "RightThumb", "LeftHip", "RightHip", "LeftKnee", "RightKnee", "LeftAnkle", "RightAnkle",
        "LeftHeel", "RightHeel", "LeftFootIndex", "RightFootIndex"};
    return joint >= 0 && joint < 33 ? names[joint] : "";
}

bool BodyTracker::start(const QString &program, const QStringList &arguments)
{
    width = height = 0;
    return helper.start(program, arguments);
}

bool BodyTracker::ready(int waitMs)
{
    if (!helper.ready(waitMs))
        return false;
    const QList<int> &header = helper.header();
    if (header.size() < 2 || header[0] <= 0 || header[1] <= 0)
        return false;
    width = header[0];
    height = header[1];
    return true;
}

bool BodyTracker::locate(const QImage &frame, BodyPose &pose)
{
    pose = {};
    if (!helper.started() || width <= 0 || height <= 0 || frame.isNull())
        return false;
    QImage picture = frame;
    if (picture.size() != QSize(width, height))
        picture = picture.scaled(width, height, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    if (picture.format() != QImage::Format_RGB888)
        picture = picture.convertToFormat(QImage::Format_RGB888);
    QByteArray request(reinterpret_cast<const char *>(picture.constBits()), picture.sizeInBytes());
    QByteArray answer;
    const qsizetype floats = 4 * 33 + 3 * 33 + 1;
    if (!helper.exchange(request, answer, floats * 4, 3000) || answer.size() != floats * 4)
        return false;
    const auto number = [&](int i) { return qFromLittleEndian<float>(answer.constData() + i * 4); };
    int at = 0;
    for (int j = 0; j < 33; ++j) {
        BodyPose::Joint &joint = pose.joints[size_t(j)];
        joint.x = number(at++);
        joint.y = number(at++);
        joint.z = number(at++);
        joint.visibility = number(at++);
    }
    for (int j = 0; j < 33; ++j) {
        BodyPose::Joint &joint = pose.joints[size_t(j)];
        joint.world = QVector3D(number(at), number(at + 1), number(at + 2));
        at += 3;
    }
    pose.valid = number(at) > 0.5f;
    return true;
}
