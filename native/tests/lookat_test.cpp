#include "lookat.h"

#include <QDebug>

// The turn a LookAt gives an object, without a scene.
static int failures = 0;
static void check(bool ok, const char *what)
{
    if (!ok) {
        ++failures;
        qWarning("FAIL %s", what);
    }
}

static bool near(const QVector3D &a, const QVector3D &b)
{
    return (a - b).length() < 1e-4f;
}

int main()
{
    // An object at (0, 0, -50), twice as big, turned with its head a quarter about y.
    QMatrix4x4 object;
    object.translate(0, 0, -50);
    object.rotate(QQuaternion::fromAxisAndAngle(0, 1, 0, 90));
    object.scale(2);
    QMatrix4x4 camera;
    camera.translate(30, 0, 0);

    LensLookAt look;
    look.on = true;
    look.aim = 6;  // z toward, y up
    look.up = 8;   // the object's own y
    look.mode = 2; // along the target's z
    QMatrix4x4 turned = lookAtTurned(look, object, camera);
    check(near(turned.column(3).toVector3D(), QVector3D(0, 0, -50)), "the object stays where it is");
    check(near(turned.column(2).toVector3D(), QVector3D(0, 0, 2)) && near(turned.column(1).toVector3D(), QVector3D(0, 2, 0)) &&
              near(turned.column(0).toVector3D(), QVector3D(2, 0, 0)),
          "along the target's direction: the camera's own axes, at the object's size");

    look.aim = 12; // z away
    turned = lookAtTurned(look, object, camera);
    check(near(turned.column(2).toVector3D(), QVector3D(0, 0, -2)) && near(turned.column(0).toVector3D(), QVector3D(-2, 0, 0)) &&
              near(turned.column(1).toVector3D(), QVector3D(0, 2, 0)),
          "the aim reversed: z and x turn about, y stays up");

    look.aim = 6;
    look.mode = 1; // toward the target's place
    look.up = 2;   // the scene's y
    turned = lookAtTurned(look, object, camera);
    const QVector3D toCamera = QVector3D(30, 0, 50).normalized();
    check(near(turned.column(2).toVector3D().normalized(), toCamera), "toward a point: z points at the target");
    check(near(turned.column(1).toVector3D().normalized(), QVector3D(0, 1, 0)), "with the scene's y up");
    check(QVector3D::dotProduct(QVector3D::crossProduct(turned.column(0).toVector3D(), turned.column(1).toVector3D()), turned.column(2).toVector3D()) > 0,
          "and the axes stay right-handed");

    look.aim = 1; // x toward, y up
    turned = lookAtTurned(look, object, camera);
    check(near(turned.column(0).toVector3D().normalized(), toCamera) && near(turned.column(1).toVector3D().normalized(), QVector3D(0, 1, 0)),
          "another aim axis: x points at the target");
    check(QVector3D::dotProduct(QVector3D::crossProduct(turned.column(0).toVector3D(), turned.column(1).toVector3D()), turned.column(2).toVector3D()) > 0,
          "right-handed again");

    // Up along the aim: any up square to it, and no numbers that are not numbers.
    look.aim = 6;
    QMatrix4x4 above;
    above.translate(0, 100, -50);
    turned = lookAtTurned(look, object, above);
    check(near(turned.column(2).toVector3D().normalized(), QVector3D(0, 1, 0)) && !std::isnan(turned(0, 0)) && turned.column(0).toVector3D().length() > 1.9f,
          "a target straight overhead still gives a whole turn");

    // A target at the object's own place: nothing to aim at, the object is left alone.
    look.mode = 1;
    QMatrix4x4 same;
    same.translate(0, 0, -50);
    check(lookAtTurned(look, object, same) == object, "a target at the object's own place leaves it as it is");

    if (failures)
        return 1;
    qInfo("look-at tests passed");
    return 0;
}
