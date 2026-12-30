// Example user script: rotate model nodes with quaternions/Euler degrees.
// Run:  HTool.ScriptHost run examples/RotateNode.cs
using HTool.Scripting;

var scene = new SceneGraph("truck");
ModelNode cab = scene.Add(new ModelNode("cab",
    Transform3D.FromEulerDegrees(new Vector3D(0, 1.2, 0), pitchX: 0, yawY: 0, rollZ: 0)));
ModelNode mirror = cab.AddChild(new ModelNode("mirror_left",
    Transform3D.FromPosition(new Vector3D(1.1, 0.6, -0.4))));
ModelNode wheel = scene.Add(new ModelNode("wheel_fl",
    Transform3D.FromPosition(new Vector3D(-0.9, 0.5, -1.8))));

Console.WriteLine($"mirror world before: {mirror.WorldPosition}");
cab.RotateEulerDegrees(pitchX: 0, yawY: 90, rollZ: 0);
Console.WriteLine($"cab yaw now: {cab.Transform.Rotation.EulerDegrees.YawY:0.###} degrees");
Console.WriteLine($"mirror world after 90 deg yaw: {mirror.WorldPosition}");

// Quaternion directly: +90 deg around Y sends +X to -Z (right-handed, Y up).
Quaternion q = Quaternion.FromAxisAngleDegrees(Vector3D.UnitY, 90);
Console.WriteLine($"q * (1,0,0) = {q.Rotate(Vector3D.UnitX)}");

// Orbit a wheel around the truck origin, then check scene bounds.
wheel.OrbitAroundParentOrigin(Rotation.YawDegrees(180));
Console.WriteLine($"wheel after 180 deg orbit: {wheel.WorldPosition}");
(Vector3D min, Vector3D max) = scene.WorldBounds();
Console.WriteLine($"scene bounds: min={min} max={max}");
return 0;
