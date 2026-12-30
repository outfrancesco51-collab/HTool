// HTool.Scripting — original 3D math for ETS2 mod scripting.
// Convention: right-handed coordinates, Y up, angles in degrees at the API
// surface (radians only where the name says so). Euler order is
// yaw (Y) * pitch (X) * roll (Z), applied to column vectors.
using System.Globalization;

namespace HTool.Scripting;

/// <summary>Immutable double-precision 3D vector.</summary>
public readonly record struct Vector3D(double X, double Y, double Z)
{
    public static Vector3D Zero => new(0, 0, 0);
    public static Vector3D One => new(1, 1, 1);
    public static Vector3D UnitX => new(1, 0, 0);
    public static Vector3D UnitY => new(0, 1, 0);
    public static Vector3D UnitZ => new(0, 0, 1);

    public double LengthSquared => X * X + Y * Y + Z * Z;
    public double Length => Math.Sqrt(LengthSquared);

    public Vector3D Normalized
    {
        get
        {
            double len = Length;
            return len < 1e-12 ? Zero : this / len;
        }
    }

    public double Dot(Vector3D other) => X * other.X + Y * other.Y + Z * other.Z;

    public Vector3D Cross(Vector3D other) => new(
        Y * other.Z - Z * other.Y,
        Z * other.X - X * other.Z,
        X * other.Y - Y * other.X);

    public double DistanceTo(Vector3D other) => (this - other).Length;

    public Vector3D ComponentMultiply(Vector3D other) => new(X * other.X, Y * other.Y, Z * other.Z);

    public static Vector3D Lerp(Vector3D a, Vector3D b, double t) => a + (b - a) * t;

    public static Vector3D operator +(Vector3D a, Vector3D b) => new(a.X + b.X, a.Y + b.Y, a.Z + b.Z);
    public static Vector3D operator -(Vector3D a, Vector3D b) => new(a.X - b.X, a.Y - b.Y, a.Z - b.Z);
    public static Vector3D operator -(Vector3D a) => new(-a.X, -a.Y, -a.Z);
    public static Vector3D operator *(Vector3D a, double s) => new(a.X * s, a.Y * s, a.Z * s);
    public static Vector3D operator *(double s, Vector3D a) => a * s;
    public static Vector3D operator /(Vector3D a, double s) => new(a.X / s, a.Y / s, a.Z / s);

    public bool ApproxEquals(Vector3D other, double epsilon = 1e-9) =>
        Math.Abs(X - other.X) <= epsilon && Math.Abs(Y - other.Y) <= epsilon && Math.Abs(Z - other.Z) <= epsilon;

    public override string ToString() => string.Create(CultureInfo.InvariantCulture, $"({X:0.######}, {Y:0.######}, {Z:0.######})");
}

/// <summary>Immutable double-precision quaternion (W + Xi + Yj + Zk).</summary>
public readonly record struct Quaternion(double W, double X, double Y, double Z)
{
    public static Quaternion Identity => new(1, 0, 0, 0);

    public double LengthSquared => W * W + X * X + Y * Y + Z * Z;
    public double Length => Math.Sqrt(LengthSquared);

    public Quaternion Normalized
    {
        get
        {
            double len = Length;
            return len < 1e-12 ? Identity : new Quaternion(W / len, X / len, Y / len, Z / len);
        }
    }

    public Quaternion Conjugate => new(W, -X, -Y, -Z);

    public Quaternion Inverse
    {
        get
        {
            double ls = LengthSquared;
            if (ls < 1e-24) throw new InvalidOperationException("Cannot invert a zero quaternion.");
            Quaternion c = Conjugate;
            return new Quaternion(c.W / ls, c.X / ls, c.Y / ls, c.Z / ls);
        }
    }

    public static Quaternion FromAxisAngleRadians(Vector3D axis, double angleRadians)
    {
        Vector3D a = axis.Normalized;
        if (a.LengthSquared < 0.5) throw new ArgumentException("Rotation axis must be non-zero.", nameof(axis));
        double half = angleRadians / 2.0;
        double s = Math.Sin(half);
        return new Quaternion(Math.Cos(half), a.X * s, a.Y * s, a.Z * s).Normalized;
    }

    public static Quaternion FromAxisAngleDegrees(Vector3D axis, double angleDegrees) =>
        FromAxisAngleRadians(axis, angleDegrees * Math.PI / 180.0);

    /// <summary>Euler angles in degrees: pitch around X, yaw around Y, roll around Z.
    /// Composition order: yaw * pitch * roll.</summary>
    public static Quaternion FromEulerDegrees(double pitchX, double yawY, double rollZ)
    {
        Quaternion qx = FromAxisAngleDegrees(Vector3D.UnitX, pitchX);
        Quaternion qy = FromAxisAngleDegrees(Vector3D.UnitY, yawY);
        Quaternion qz = FromAxisAngleDegrees(Vector3D.UnitZ, rollZ);
        return (qy * qx * qz).Normalized;
    }

    /// <summary>Inverse of <see cref="FromEulerDegrees"/> (degrees). Near gimbal lock
    /// (|pitch| = 90) roll is reported as 0 and the remaining angle goes to yaw.</summary>
    public (double PitchX, double YawY, double RollZ) ToEulerDegrees()
    {
        Quaternion q = Normalized;
        // Rotation matrix elements for yaw*pitch*roll.
        double m02 = 2.0 * (q.X * q.Z + q.W * q.Y);
        double m12 = 2.0 * (q.Y * q.Z - q.W * q.X);
        double m22 = 1.0 - 2.0 * (q.X * q.X + q.Y * q.Y);
        double m10 = 2.0 * (q.X * q.Y + q.W * q.Z);
        double m11 = 1.0 - 2.0 * (q.X * q.X + q.Z * q.Z);
        double m00 = 1.0 - 2.0 * (q.Y * q.Y + q.Z * q.Z);
        double m20 = 2.0 * (q.X * q.Z - q.W * q.Y);

        double pitch = Math.Asin(Math.Clamp(-m12, -1.0, 1.0));
        double yaw, roll;
        if (Math.Abs(Math.Cos(pitch)) > 1e-9)
        {
            yaw = Math.Atan2(m02, m22);
            roll = Math.Atan2(m10, m11);
        }
        else
        {
            yaw = Math.Atan2(-m20, m00);
            roll = 0.0;
        }
        const double rad2deg = 180.0 / Math.PI;
        return (pitch * rad2deg, yaw * rad2deg, roll * rad2deg);
    }

    /// <summary>Hamilton product: (a * b) applies b first, then a.</summary>
    public static Quaternion operator *(Quaternion a, Quaternion b) => new(
        a.W * b.W - a.X * b.X - a.Y * b.Y - a.Z * b.Z,
        a.W * b.X + a.X * b.W + a.Y * b.Z - a.Z * b.Y,
        a.W * b.Y - a.X * b.Z + a.Y * b.W + a.Z * b.X,
        a.W * b.Z + a.X * b.Y - a.Y * b.X + a.Z * b.W);

    public Vector3D Rotate(Vector3D v)
    {
        Quaternion q = Normalized;
        var u = new Vector3D(q.X, q.Y, q.Z);
        // v' = v + 2 * u x (u x v + w v)
        return v + 2.0 * u.Cross(u.Cross(v) + q.W * v);
    }

    public static Quaternion Slerp(Quaternion a, Quaternion b, double t)
    {
        a = a.Normalized; b = b.Normalized;
        double dot = a.W * b.W + a.X * b.X + a.Y * b.Y + a.Z * b.Z;
        if (dot < 0) { b = new Quaternion(-b.W, -b.X, -b.Y, -b.Z); dot = -dot; }
        if (dot > 0.9995)
        {
            return new Quaternion(
                a.W + t * (b.W - a.W), a.X + t * (b.X - a.X),
                a.Y + t * (b.Y - a.Y), a.Z + t * (b.Z - a.Z)).Normalized;
        }
        double theta = Math.Acos(Math.Clamp(dot, -1, 1));
        double sin = Math.Sin(theta);
        double wa = Math.Sin((1 - t) * theta) / sin;
        double wb = Math.Sin(t * theta) / sin;
        return new Quaternion(
            wa * a.W + wb * b.W, wa * a.X + wb * b.X,
            wa * a.Y + wb * b.Y, wa * a.Z + wb * b.Z).Normalized;
    }

    public Matrix4x4D ToMatrix() => Matrix4x4D.FromQuaternion(this);

    public bool ApproxEquals(Quaternion other, double epsilon = 1e-9)
    {
        // q and -q are the same rotation.
        double sign = (W * other.W + X * other.X + Y * other.Y + Z * other.Z) < 0 ? -1 : 1;
        return Math.Abs(W - sign * other.W) <= epsilon
            && Math.Abs(X - sign * other.X) <= epsilon
            && Math.Abs(Y - sign * other.Y) <= epsilon
            && Math.Abs(Z - sign * other.Z) <= epsilon;
    }

    public override string ToString() => string.Create(CultureInfo.InvariantCulture, $"(w={W:0.######}; x={X:0.######}, y={Y:0.######}, z={Z:0.######})");
}

/// <summary>Friendly rotation wrapper around <see cref="Quaternion"/> for scripts.</summary>
public readonly record struct Rotation(Quaternion Quaternion)
{
    public static Rotation Identity => new(Quaternion.Identity);
    public static Rotation FromEulerDegrees(double pitchX, double yawY, double rollZ) =>
        new(Quaternion.FromEulerDegrees(pitchX, yawY, rollZ));
    public static Rotation FromAxisAngleDegrees(Vector3D axis, double degrees) =>
        new(Quaternion.FromAxisAngleDegrees(axis, degrees));
    public static Rotation YawDegrees(double degrees) => FromEulerDegrees(0, degrees, 0);
    public static Rotation PitchDegrees(double degrees) => FromEulerDegrees(degrees, 0, 0);
    public static Rotation RollDegrees(double degrees) => FromEulerDegrees(0, 0, degrees);

    public (double PitchX, double YawY, double RollZ) EulerDegrees => Quaternion.ToEulerDegrees();
    public Vector3D Apply(Vector3D v) => Quaternion.Rotate(v);
    /// <summary>Returns the rotation that applies this rotation first, then <paramref name="next"/>.</summary>
    public Rotation Then(Rotation next) => new((next.Quaternion * Quaternion).Normalized);
    public Rotation Inverse => new(Quaternion.Inverse);
    public Matrix4x4D ToMatrix() => Quaternion.ToMatrix();
    public override string ToString() => Quaternion.ToString();
}

/// <summary>Row-major 4x4 matrix for column vectors: p' = M * p.</summary>
public sealed class Matrix4x4D
{
    private readonly double[,] _m = new double[4, 4];

    public double this[int row, int col]
    {
        get => _m[row, col];
        set => _m[row, col] = value;
    }

    public static Matrix4x4D Identity
    {
        get { var m = new Matrix4x4D(); for (int i = 0; i < 4; i++) m._m[i, i] = 1; return m; }
    }

    public static Matrix4x4D FromQuaternion(Quaternion q)
    {
        q = q.Normalized;
        double w = q.W, x = q.X, y = q.Y, z = q.Z;
        var m = Identity;
        m._m[0, 0] = 1 - 2 * (y * y + z * z); m._m[0, 1] = 2 * (x * y - w * z); m._m[0, 2] = 2 * (x * z + w * y);
        m._m[1, 0] = 2 * (x * y + w * z); m._m[1, 1] = 1 - 2 * (x * x + z * z); m._m[1, 2] = 2 * (y * z - w * x);
        m._m[2, 0] = 2 * (x * z - w * y); m._m[2, 1] = 2 * (y * z + w * x); m._m[2, 2] = 1 - 2 * (x * x + y * y);
        return m;
    }

    public static Matrix4x4D FromTranslation(Vector3D t)
    {
        var m = Identity; m._m[0, 3] = t.X; m._m[1, 3] = t.Y; m._m[2, 3] = t.Z; return m;
    }

    public static Matrix4x4D FromScale(Vector3D s)
    {
        var m = Identity; m._m[0, 0] = s.X; m._m[1, 1] = s.Y; m._m[2, 2] = s.Z; return m;
    }

    public static Matrix4x4D operator *(Matrix4x4D a, Matrix4x4D b)
    {
        var r = new Matrix4x4D();
        for (int i = 0; i < 4; i++)
            for (int j = 0; j < 4; j++)
            {
                double sum = 0;
                for (int k = 0; k < 4; k++) sum += a._m[i, k] * b._m[k, j];
                r._m[i, j] = sum;
            }
        return r;
    }

    public Vector3D TransformPoint(Vector3D p)
    {
        double x = _m[0, 0] * p.X + _m[0, 1] * p.Y + _m[0, 2] * p.Z + _m[0, 3];
        double y = _m[1, 0] * p.X + _m[1, 1] * p.Y + _m[1, 2] * p.Z + _m[1, 3];
        double z = _m[2, 0] * p.X + _m[2, 1] * p.Y + _m[2, 2] * p.Z + _m[2, 3];
        double w = _m[3, 0] * p.X + _m[3, 1] * p.Y + _m[3, 2] * p.Z + _m[3, 3];
        return Math.Abs(w) < 1e-12 || Math.Abs(w - 1) < 1e-12 ? new Vector3D(x, y, z) : new Vector3D(x / w, y / w, z / w);
    }

    public Vector3D TransformDirection(Vector3D d) => new(
        _m[0, 0] * d.X + _m[0, 1] * d.Y + _m[0, 2] * d.Z,
        _m[1, 0] * d.X + _m[1, 1] * d.Y + _m[1, 2] * d.Z,
        _m[2, 0] * d.X + _m[2, 1] * d.Y + _m[2, 2] * d.Z);

    public double[] ToRowMajorArray()
    {
        var a = new double[16];
        for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++) a[i * 4 + j] = _m[i, j];
        return a;
    }
}

/// <summary>Position + rotation + scale. Apply: p' = R * (S . p) + T.
/// Compose assumes the result is representable without shear; with
/// non-uniform scale under rotation the exact result needs a full matrix
/// (<see cref="ToMatrix"/> composed with <see cref="Matrix4x4D"/> multiplication).</summary>
public sealed class Transform3D
{
    public Vector3D Position { get; set; }
    public Rotation Rotation { get; set; }
    public Vector3D Scale { get; set; }

    public Transform3D() : this(Vector3D.Zero, Rotation.Identity, Vector3D.One) { }

    public Transform3D(Vector3D position, Rotation rotation, Vector3D scale)
    {
        Position = position;
        Rotation = rotation;
        Scale = scale;
    }

    public static Transform3D Identity => new();
    public static Transform3D FromPosition(Vector3D p) => new(p, Rotation.Identity, Vector3D.One);
    public static Transform3D FromEulerDegrees(Vector3D p, double pitchX, double yawY, double rollZ) =>
        new(p, Rotation.FromEulerDegrees(pitchX, yawY, rollZ), Vector3D.One);

    public Transform3D Clone() => new(Position, Rotation, Scale);

    public Vector3D Apply(Vector3D point) => Rotation.Apply(point.ComponentMultiply(Scale)) + Position;
    public Vector3D ApplyDirection(Vector3D direction) => Rotation.Apply(direction.ComponentMultiply(Scale));

    /// <summary>this ∘ child: applying the result equals applying child, then this.</summary>
    public Transform3D Compose(Transform3D child)
    {
        ArgumentNullException.ThrowIfNull(child);
        return new Transform3D(
            Apply(child.Position),
            new Rotation((Rotation.Quaternion * child.Rotation.Quaternion).Normalized),
            Scale.ComponentMultiply(child.Scale));
    }

    public Transform3D Inverse()
    {
        if (Math.Abs(Scale.X) < 1e-12 || Math.Abs(Scale.Y) < 1e-12 || Math.Abs(Scale.Z) < 1e-12)
            throw new InvalidOperationException("Cannot invert a transform with a zero scale component.");
        var invScale = new Vector3D(1 / Scale.X, 1 / Scale.Y, 1 / Scale.Z);
        Rotation invRot = Rotation.Inverse;
        Vector3D invPos = invRot.Apply(-Position).ComponentMultiply(invScale);
        return new Transform3D(invPos, invRot, invScale);
    }

    /// <summary>Rotates this transform in place around its own origin (local space).</summary>
    public void Rotate(Rotation rotation) => Rotation = Rotation.Then(rotation);

    public void RotateEulerDegrees(double pitchX, double yawY, double rollZ) =>
        Rotate(Rotation.FromEulerDegrees(pitchX, yawY, rollZ));

    public Matrix4x4D ToMatrix() =>
        Matrix4x4D.FromTranslation(Position) * Rotation.ToMatrix() * Matrix4x4D.FromScale(Scale);

    public override string ToString() =>
        string.Create(CultureInfo.InvariantCulture, $"pos={Position} rot={Rotation} scale={Scale}");
}
