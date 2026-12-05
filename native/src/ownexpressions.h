#pragma once

#include <QHash>
#include <QList>
#include <QString>

#include <vector>

// A face's expression without the original client's face mesh files: the 52
// scores of the open blendshape model our own tracker's helper runs
// (tools/face_landmarks.py), under the 51 names the original's model gives
// its expression weights, which are the names Lens scripts ask for
// (Head.getExpressionWeightByName). Both sets follow Apple's ARKit list, the
// original's in its first naming; the pairing is by meaning. Two pairs are by
// elimination and marked so.
inline QHash<QString, double> namedOwnExpressions(const QList<float> &scores)
{
    // The open model's order ("_neutral" is its first score and has no counterpart).
    static const char *const names[52] = {
        nullptr, "BrowsDownLeft", "BrowsDownRight", "BrowsUpCenter", "BrowsUpLeft", "BrowsUpRight", "Puff", "CheekSquintLeft",
        "CheekSquintRight", "EyeBlinkLeft", "EyeBlinkRight", "EyeDownLeft", "EyeDownRight", "EyeInLeft", "EyeInRight", "EyeOutLeft",
        "EyeOutRight", "EyeUpLeft", "EyeUpRight", "EyeSquintLeft", "EyeSquintRight", "EyeOpenLeft", "EyeOpenRight", "JawForward",
        "JawLeft", "JawOpen", "JawRight", "MouthClose", "MouthDimpleLeft", "MouthDimpleRight", "MouthFrownLeft", "MouthFrownRight",
        "LipsFunnel", "MouthLeft", "LowerLipDownLeft", "LowerLipDownRight",
        "MouthUpLeft", "MouthUpRight", // the open model's mouthPress: paired by elimination
        "LipsPucker", "MouthRight", "LowerLipClose", "UpperLipClose", "LowerLipRaise", "UpperLipRaise", "MouthSmileLeft",
        "MouthSmileRight", "MouthStretchLeft", "MouthStretchRight", "UpperLipUpLeft", "UpperLipUpRight", "SneerLeft", "SneerRight"};
    QHash<QString, double> named;
    if (scores.size() < 52)
        return named;
    for (int i = 1; i < 52; ++i)
        named.insert(QString::fromLatin1(names[i]), double(scores[i]));
    return named;
}

// The same scores as weights in the order of `names` (a face basis's expression names); zero for a
// name the open model has no score for. Empty when there are no scores.
inline std::vector<float> ownExpressionWeights(const QList<QByteArray> &names, const QList<float> &scores)
{
    const QHash<QString, double> named = namedOwnExpressions(scores);
    std::vector<float> weights;
    if (named.isEmpty())
        return weights;
    weights.reserve(size_t(names.size()));
    for (const QByteArray &name : names)
        weights.push_back(float(named.value(QString::fromLatin1(name), 0.0)));
    return weights;
}

