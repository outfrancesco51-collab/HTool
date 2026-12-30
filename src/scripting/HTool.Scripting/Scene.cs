// HTool.Scripting — scene graph of model nodes with 3D transforms.
namespace HTool.Scripting;

/// <summary>One node of a model/scene hierarchy (truck part, accessory anchor,
/// prefab piece, ...). Local transform is relative to the parent.</summary>
public sealed class ModelNode
{
    private readonly List<ModelNode> _children = new();

    public string Name { get; set; }
    public Transform3D Transform { get; set; }
    /// <summary>Optional model path, e.g. /vehicle/truck/.../model.pmd</summary>
    public string? ModelPath { get; set; }
    /// <summary>Optional material path (.mat).</summary>
    public string? MaterialPath { get; set; }
    public ModelNode? Parent { get; private set; }
    public IReadOnlyList<ModelNode> Children => _children;

    public ModelNode(string name, Transform3D? transform = null)
    {
        Name = name ?? throw new ArgumentNullException(nameof(name));
        Transform = transform ?? Transform3D.Identity;
    }

    public ModelNode AddChild(ModelNode child)
    {
        ArgumentNullException.ThrowIfNull(child);
        if (child.Parent is not null)
            throw new InvalidOperationException($"Node '{child.Name}' already has a parent ('{child.Parent.Name}').");
        // Cycle guard: child must not be an ancestor of this node.
        for (ModelNode? n = this; n is not null; n = n.Parent)
            if (ReferenceEquals(n, child))
                throw new InvalidOperationException("Adding this child would create a cycle.");
        child.Parent = this;
        _children.Add(child);
        return child;
    }

    public bool RemoveChild(ModelNode child)
    {
        if (_children.Remove(child)) { child.Parent = null; return true; }
        return false;
    }

    /// <summary>World transform: ancestors composed root-first.</summary>
    public Transform3D WorldTransform
    {
        get
        {
            var chain = new List<ModelNode>();
            for (ModelNode? n = this; n is not null; n = n.Parent) chain.Add(n);
            chain.Reverse();
            Transform3D result = Transform3D.Identity;
            foreach (ModelNode n in chain) result = result.Compose(n.Transform);
            return result;
        }
    }

    public Vector3D WorldPosition => WorldTransform.Position;

    /// <summary>Applies a rotation to this node (local space), optionally to all descendants too.</summary>
    public void ApplyRotation(Rotation rotation, bool recursive = false)
    {
        Transform.Rotate(rotation);
        if (recursive)
            foreach (ModelNode child in _children) child.ApplyRotation(rotation, recursive: true);
    }

    public void RotateEulerDegrees(double pitchX, double yawY, double rollZ, bool recursive = false) =>
        ApplyRotation(Rotation.FromEulerDegrees(pitchX, yawY, rollZ), recursive);

    /// <summary>Rotates the node's local position around the parent origin and
    /// adds the same rotation to its orientation (orbit-style edit).</summary>
    public void OrbitAroundParentOrigin(Rotation rotation)
    {
        Transform.Position = rotation.Apply(Transform.Position);
        Transform.Rotate(rotation);
    }

    public ModelNode? Find(string name)
    {
        if (string.Equals(Name, name, StringComparison.OrdinalIgnoreCase)) return this;
        foreach (ModelNode child in _children)
        {
            ModelNode? hit = child.Find(name);
            if (hit is not null) return hit;
        }
        return null;
    }

    public IEnumerable<ModelNode> Flatten()
    {
        yield return this;
        foreach (ModelNode child in _children)
            foreach (ModelNode node in child.Flatten())
                yield return node;
    }

    public override string ToString() => $"{Name} @ {Transform.Position}";
}

/// <summary>A whole scene: one root node plus convenience queries.</summary>
public sealed class SceneGraph
{
    public ModelNode Root { get; }

    public SceneGraph(string rootName = "root") => Root = new ModelNode(rootName);
    public SceneGraph(ModelNode root) => Root = root ?? throw new ArgumentNullException(nameof(root));

    public ModelNode Add(ModelNode node, string? parentName = null)
    {
        ModelNode parent = parentName is null
            ? Root
            : Root.Find(parentName) ?? throw new KeyNotFoundException($"Parent node not found: {parentName}");
        return parent.AddChild(node);
    }

    public ModelNode? Find(string name) => Root.Find(name);
    public IReadOnlyList<ModelNode> Flatten() => Root.Flatten().ToList();

    /// <summary>Axis-aligned bounds over world positions of all nodes.</summary>
    public (Vector3D Min, Vector3D Max) WorldBounds()
    {
        var positions = Flatten().Select(n => n.WorldPosition).ToList();
        if (positions.Count == 0) return (Vector3D.Zero, Vector3D.Zero);
        return (
            new Vector3D(positions.Min(p => p.X), positions.Min(p => p.Y), positions.Min(p => p.Z)),
            new Vector3D(positions.Max(p => p.X), positions.Max(p => p.Y), positions.Max(p => p.Z)));
    }
}
