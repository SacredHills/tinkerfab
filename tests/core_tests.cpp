#include "core/ProjectIO.h"

#include <STEPControl_Reader.hxx>
#include <gtest/gtest.h>

#include <chrono>
#include <cmath>
#include <fstream>

using namespace tf;
namespace fs = std::filesystem;

namespace {

Node shape(const char* id, Vec3 position, Vec3 size)
{
    Node n = makeShape(id);
    n.position = position;
    n.size = size;
    return n;
}

double nodeVolume(const Node& n) { return volume(worldShape(n)); }

struct TempDir {
    fs::path path;
    TempDir()
    {
        path = fs::temp_directory_path() /
               ("tinkerfab-" + std::to_string(std::chrono::steady_clock::now()
                                                  .time_since_epoch()
                                                  .count()));
        fs::create_directories(path);
    }
    ~TempDir()
    {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }
};

#define EXPECT_VEC_NEAR(a, b, tol)      \
    do {                                \
        const Vec3 va = (a), vb = (b);  \
        EXPECT_NEAR(va.x, vb.x, tol);   \
        EXPECT_NEAR(va.y, vb.y, tol);   \
        EXPECT_NEAR(va.z, vb.z, tol);   \
    } while (0)

} // namespace

TEST(Primitives, EveryLibraryShapeIsAValidSolidFillingItsSize)
{
    for (const char* id : {"cube", "box", "sphere", "cylinder", "cone", "torus", "wedge",
                           "pyramid", "roof", "tube", "roundedbox", "polygon"}) {
        SCOPED_TRACE(id);
        const Node n = makeShape(id);
        EXPECT_TRUE(isValidSolid(localShape(n)));
        EXPECT_GT(volume(localShape(n)), 1.0);
        const Bounds b = exactBounds(localShape(n));
        EXPECT_VEC_NEAR(b.size(), n.size, 1e-3);
        EXPECT_VEC_NEAR(b.center(), Vec3{}, 1e-3);
        EXPECT_FALSE(localMesh(n).positions.empty());
        EXPECT_FALSE(localMesh(n).edges.empty());
    }
}

TEST(Primitives, UnevenProportionsStillFillTheRequestedSize)
{
    for (const char* id : {"sphere", "cylinder", "cone", "torus", "tube", "pyramid", "polygon"}) {
        SCOPED_TRACE(id);
        const Node n = shape(id, {}, {30, 18, 12});
        EXPECT_TRUE(isValidSolid(localShape(n)));
        EXPECT_VEC_NEAR(exactBounds(localShape(n)).size(), (Vec3{30, 18, 12}), 0.01);
    }
}

TEST(Primitives, StretchedSphereIsATrueEllipsoid)
{
    const Node n = shape("sphere", {}, {30, 18, 12});
    // Every surface point satisfies the ellipsoid equation.
    const Mesh& mesh = localMesh(n);
    for (size_t i = 0; i < mesh.positions.size(); i += 3) {
        const double x = mesh.positions[i] / 15, y = mesh.positions[i + 1] / 9,
                     z = mesh.positions[i + 2] / 6;
        ASSERT_NEAR(x * x + y * y + z * z, 1.0, 1e-4);
    }
    // OCCT integrates free-form volumes approximately, hence the 0.1% margin.
    const double expected = 4.0 / 3 * kPi * 15 * 9 * 6;
    EXPECT_NEAR(volume(localShape(n)), expected, expected * 1e-3);
}

TEST(Primitives, ExactVolumes)
{
    EXPECT_NEAR(nodeVolume(makeShape("cube")), 8000, 1e-6);
    EXPECT_NEAR(nodeVolume(makeShape("sphere")), 4.0 / 3 * kPi * 1000, 1e-3);
    EXPECT_NEAR(nodeVolume(makeShape("cylinder")), kPi * 100 * 20, 1e-3);
    EXPECT_NEAR(nodeVolume(makeShape("cone")), kPi * 100 * 20 / 3, 1e-3);
    EXPECT_NEAR(nodeVolume(makeShape("wedge")), 4000, 1e-6);
    EXPECT_NEAR(nodeVolume(makeShape("pyramid")), 400.0 * 20 / 3, 1e-6);
    EXPECT_NEAR(nodeVolume(makeShape("tube")), kPi * (100 - 64) * 20, 1e-3);
}

TEST(Primitives, InvalidParametersAreRejected)
{
    Node flat = makeShape("cube");
    flat.size.z = 0;
    EXPECT_THROW(localShape(flat), GeometryError);
    Node thick = makeShape("tube");
    thick.wall = 15;
    EXPECT_THROW(localShape(thick), GeometryError);
    Node line = makeShape("polygon");
    line.sides = 2;
    EXPECT_THROW(localShape(line), GeometryError);
}

TEST(Transforms, RotationAndPositionApplyToRealGeometry)
{
    Node n = shape("box", {10, 20, 30}, {40, 20, 10});
    n.rotation = {0, 0, 90};
    const Bounds b = worldBounds(n);
    EXPECT_VEC_NEAR(b.size(), (Vec3{20, 40, 10}), 1e-6);
    EXPECT_VEC_NEAR(b.center(), (Vec3{10, 20, 30}), 1e-6);
}

TEST(Transforms, FastWorldBoundsMatchTheKernel)
{
    for (const char* id : {"cube", "sphere", "cylinder", "cone", "torus", "wedge", "pyramid",
                           "roof", "tube", "roundedbox", "polygon"}) {
        for (const Vec3 rotation : {Vec3{}, Vec3{90, 0, 90}, Vec3{25, 40, 10}}) {
            for (const double mirror : {1.0, -1.0}) {
                SCOPED_TRACE(std::string(id) + " rx " + std::to_string(rotation.x));
                Node n = makeShape(id);
                n.position = {5, -3, 7};
                n.rotation = rotation;
                n.scale.z = mirror;
                const Bounds fast = worldBounds(n), kernel = exactBounds(worldShape(n));
                EXPECT_VEC_NEAR(fast.min, kernel.min, 0.02);
                EXPECT_VEC_NEAR(fast.max, kernel.max, 0.02);
            }
        }
    }
}

TEST(Transforms, EulerRoundTrip)
{
    for (const Vec3 e : {Vec3{10, 20, 30}, Vec3{0, 90, 45}, Vec3{-170, -90, 12}, Vec3{5, 0, 180}}) {
        const Mat3 a = rotationMatrix(e), b = rotationMatrix(eulerFromMatrix(a));
        for (int i = 0; i < 3; ++i)
            EXPECT_VEC_NEAR(a.column(i), b.column(i), 1e-6);
    }
}

TEST(Booleans, UnionSubtractIntersectVolumes)
{
    auto run = [](bool hole, GroupOp op) {
        Document doc;
        const NodeId a = doc.add(shape("cube", {0, 0, 0}, {20, 20, 20}));
        Node other = shape("cube", {10, 0, 0}, {20, 20, 20});
        other.hole = hole;
        const NodeId b = doc.add(other);
        NodeId g = 0;
        EXPECT_TRUE(doc.group({a, b}, op, &g));
        return nodeVolume(*doc.find(g));
    };
    EXPECT_NEAR(run(false, GroupOp::Combine), 12000, 1e-6);
    EXPECT_NEAR(run(true, GroupOp::Combine), 4000, 1e-6);
    EXPECT_NEAR(run(false, GroupOp::Intersect), 4000, 1e-6);
}

TEST(Booleans, DrillingAHole)
{
    Document doc;
    const NodeId block = doc.add(shape("cube", {0, 0, 10}, {20, 20, 20}));
    Node drill = shape("cylinder", {0, 0, 10}, {10, 10, 40});
    drill.hole = true;
    const NodeId hole = doc.add(drill);
    NodeId g = 0;
    ASSERT_TRUE(doc.group({block, hole}, GroupOp::Combine, &g));
    EXPECT_NEAR(nodeVolume(*doc.find(g)), 8000 - kPi * 25 * 20, 1e-3);
    EXPECT_VEC_NEAR(doc.find(g)->position, (Vec3{0, 0, 10}), 1e-6);
    EXPECT_TRUE(isValidSolid(worldShape(*doc.find(g))));
}

TEST(Booleans, FailureLeavesTheDocumentUntouched)
{
    Document doc;
    const NodeId a = doc.add(shape("cube", {0, 0, 0}, {10, 10, 10}));
    Node big = shape("cube", {0, 0, 0}, {30, 30, 30});
    big.hole = true;
    const NodeId b = doc.add(big);
    const NodeId distant = doc.add(shape("cube", {100, 0, 0}, {10, 10, 10}));
    const auto before = doc.nodes();

    Status s = doc.group({a, b}, GroupOp::Combine);
    EXPECT_FALSE(s);
    EXPECT_FALSE(s.message.empty());
    EXPECT_FALSE(doc.group({a, distant}, GroupOp::Intersect));
    EXPECT_EQ(doc.nodes(), before);
}

TEST(Grouping, UngroupRestoresObjectsAfterMovingAndRotatingTheGroup)
{
    Document doc;
    const NodeId a = doc.add(shape("box", {0, 0, 5}, {30, 10, 10}));
    const NodeId b = doc.add(shape("cube", {25, 5, 5}, {10, 10, 10}));
    NodeId g = 0;
    ASSERT_TRUE(doc.group({a, b}, GroupOp::Combine, &g));
    const Vec3 groupCenter = doc.find(g)->position;
    ASSERT_TRUE(doc.edit({g}, [](Node& n) {
        n.rotation = {0, 0, 90};
        n.position = n.position + Vec3{0, 0, 7};
    }));
    std::vector<NodeId> ids;
    ASSERT_TRUE(doc.ungroup(g, &ids));
    ASSERT_EQ(ids.size(), 2u);
    // The first child was at (0,0,5): rotate 90° about the group centre, lift 7.
    const Vec3 rel = Vec3{0, 0, 5} - groupCenter;
    EXPECT_VEC_NEAR(doc.find(ids[0])->position,
                    (groupCenter + Vec3{-rel.y, rel.x, rel.z + 7}), 1e-6);
    EXPECT_NEAR(doc.find(ids[0])->rotation.z, 90, 1e-6);
}

TEST(Grouping, StretchedGroupsResizeAndUngroup)
{
    Document doc;
    const NodeId a = doc.add(shape("cube", {0, 0, 5}, {10, 10, 10}));
    const NodeId b = doc.add(shape("cube", {20, 0, 5}, {10, 10, 10}));
    NodeId g = 0;
    ASSERT_TRUE(doc.group({a, b}, GroupOp::Combine, &g));
    EXPECT_VEC_NEAR(dimensions(*doc.find(g)), (Vec3{30, 10, 10}), 1e-6);
    ASSERT_TRUE(doc.edit({g}, [](Node& n) { n.scale.x = 2; }));
    EXPECT_VEC_NEAR(dimensions(*doc.find(g)), (Vec3{60, 10, 10}), 1e-6);
    EXPECT_NEAR(nodeVolume(*doc.find(g)), 4000, 1e-3);
    std::vector<NodeId> ids;
    ASSERT_TRUE(doc.ungroup(g, &ids));
    EXPECT_VEC_NEAR(doc.find(ids[0])->size, (Vec3{20, 10, 10}), 1e-6);
}

TEST(Grouping, UngroupRefusesToShear)
{
    Document doc;
    Node tilted = shape("cube", {0, 0, 5}, {10, 10, 10});
    tilted.rotation = {0, 0, 45};
    const NodeId a = doc.add(tilted);
    const NodeId b = doc.add(shape("cube", {20, 0, 5}, {10, 10, 10}));
    NodeId g = 0;
    ASSERT_TRUE(doc.group({a, b}, GroupOp::Combine, &g));
    ASSERT_TRUE(doc.edit({g}, [](Node& n) { n.scale.x = 2; }));
    const auto before = doc.nodes();
    EXPECT_FALSE(doc.ungroup(g));
    EXPECT_EQ(doc.nodes(), before);
}

TEST(Document, UndoRedoAndInteractions)
{
    Document doc;
    const NodeId id = doc.add(makeShape("cube"));
    doc.beginInteraction();
    for (int i = 1; i <= 5; ++i)
        ASSERT_TRUE(doc.edit({id}, [i](Node& n) { n.position.x = i; }));
    doc.endInteraction();
    doc.undo(); // the whole drag is one step
    EXPECT_EQ(doc.find(id)->position.x, 0);
    doc.redo();
    EXPECT_EQ(doc.find(id)->position.x, 5);
    doc.undo();
    doc.undo();
    EXPECT_TRUE(doc.nodes().empty());
    EXPECT_FALSE(doc.canUndo());
}

TEST(Document, EditsThatChangeNothingAddNoUndoStep)
{
    Document doc;
    const NodeId id = doc.add(makeShape("cube"));
    doc.markSaved();
    ASSERT_TRUE(doc.edit({id}, [](Node& n) { n.name = "Cube"; }));
    EXPECT_FALSE(doc.isModified());
    doc.undo();
    EXPECT_TRUE(doc.nodes().empty());
}

TEST(Document, LockedObjectsCannotBeMovedOrDeleted)
{
    Document doc;
    const NodeId id = doc.add(makeShape("cube"));
    ASSERT_TRUE(doc.edit({id}, [](Node& n) { n.locked = true; }));
    EXPECT_FALSE(doc.edit({id}, [](Node& n) { n.position.x = 9; }));
    EXPECT_FALSE(doc.remove({id}));
    EXPECT_EQ(doc.find(id)->position.x, 0);
    EXPECT_TRUE(doc.edit({id}, [](Node& n) { n.locked = false; }));
    EXPECT_TRUE(doc.remove({id}));
}

TEST(Document, AlignDistributeDuplicate)
{
    Document doc;
    const NodeId a = doc.add(shape("cube", {0, 0, 5}, {10, 10, 10}));
    const NodeId b = doc.add(shape("cube", {13, 8, 10}, {20, 20, 20}));
    const NodeId c = doc.add(shape("cube", {60, -4, 5}, {10, 10, 10}));
    ASSERT_TRUE(doc.align({a, b, c}, 1, AlignMode::Min));
    EXPECT_NEAR(worldBounds(*doc.find(a)).min.y, worldBounds(*doc.find(b)).min.y, 1e-6);
    EXPECT_NEAR(worldBounds(*doc.find(b)).min.y, worldBounds(*doc.find(c)).min.y, 1e-6);
    ASSERT_TRUE(doc.distribute({a, b, c}, 0));
    const double gap1 = worldBounds(*doc.find(b)).min.x - worldBounds(*doc.find(a)).max.x;
    const double gap2 = worldBounds(*doc.find(c)).min.x - worldBounds(*doc.find(b)).max.x;
    EXPECT_NEAR(gap1, gap2, 1e-6);
    const auto copies = doc.duplicate({a}, {5, 0, 0});
    ASSERT_EQ(copies.size(), 1u);
    EXPECT_NE(copies[0], a);
    EXPECT_NEAR(doc.find(copies[0])->position.x, doc.find(a)->position.x + 5, 1e-9);
}

TEST(Document, MirrorReflectsTheActualGeometry)
{
    Document doc;
    Node wedge = shape("wedge", {3, 4, 5}, {20, 10, 8});
    wedge.rotation = {15, 25, 35};
    const NodeId id = doc.add(wedge);
    const Bounds before = worldBounds(*doc.find(id));
    ASSERT_TRUE(doc.mirror({id}, 0));
    const Bounds after = worldBounds(*doc.find(id));
    const double center = before.center().x;
    EXPECT_NEAR(after.min.x, 2 * center - before.max.x, 1e-6);
    EXPECT_NEAR(after.max.x, 2 * center - before.min.x, 1e-6);
    EXPECT_NEAR(after.min.y, before.min.y, 1e-6);
    EXPECT_NEAR(after.max.z, before.max.z, 1e-6);
    EXPECT_NEAR(nodeVolume(*doc.find(id)), 800, 1e-6);
}

TEST(Picking, RayHitsTransformedObject)
{
    Node n = shape("cube", {50, 0, 10}, {20, 20, 20});
    const auto hit = intersectRay(n, {50, 0, 100}, {0, 0, -1});
    ASSERT_TRUE(hit);
    EXPECT_NEAR(*hit, 80, 1e-6);
    EXPECT_FALSE(intersectRay(n, {0, 0, 100}, {0, 0, -1}));
}

TEST(Project, SaveAndReopenKeepsEditableGeometry)
{
    TempDir dir;
    const fs::path file = dir.path / "model.cadproj";
    Document doc;
    doc.units = Units::Inches;
    doc.snapStep = 0.5;
    const NodeId a = doc.add(shape("cube", {0, 0, 10}, {20, 20, 20}));
    Node drill = shape("cylinder", {0, 0, 10}, {8, 8, 30});
    drill.hole = true;
    NodeId g = 0;
    ASSERT_TRUE(doc.group({a, doc.add(drill)}, GroupOp::Combine, &g));
    Node rounded = makeShape("roundedbox");
    rounded.name = "Lid ü";
    rounded.transparency = 0.4;
    rounded.locked = true;
    doc.add(rounded);
    CameraState cam;
    cam.yaw = 12;
    cam.orthographic = true;
    const double expected = nodeVolume(*doc.find(g));
    ASSERT_TRUE(saveProject(doc, cam, file));

    Document loaded;
    CameraState loadedCam;
    ASSERT_TRUE(loadProject(file, loaded, loadedCam));
    ASSERT_EQ(loaded.nodes().size(), 2u);
    EXPECT_EQ(loaded.units, Units::Inches);
    EXPECT_EQ(loaded.snapStep, 0.5);
    EXPECT_EQ(loadedCam.yaw, 12);
    EXPECT_TRUE(loadedCam.orthographic);
    EXPECT_EQ(loaded.nodes()[0]->children.size(), 2u);
    EXPECT_NEAR(nodeVolume(*loaded.nodes()[0]), expected, 1e-6);
    EXPECT_EQ(loaded.nodes()[1]->name, "Lid ü");
    EXPECT_TRUE(loaded.nodes()[1]->locked);
    EXPECT_FALSE(loaded.isModified());
    EXPECT_TRUE(loaded.ungroup(loaded.nodes()[0]->id));

    ASSERT_TRUE(saveProject(doc, cam, file));
    EXPECT_TRUE(fs::exists(dir.path / "model.cadproj.bak"));
}

TEST(Project, BadFilesAreRefusedWithoutChangingTheDocument)
{
    Document doc;
    doc.add(makeShape("cube"));
    const auto before = doc.nodes();
    CameraState cam;
    for (const char* text :
         {"not json", "{}", R"({"format":"tinkerfab-project","version":999,"objects":[]})",
          R"({"format":"tinkerfab-project","version":1,"objects":[{"name":"x"}]})",
          R"({"format":"tinkerfab-project","version":1,"objects":5})"}) {
        SCOPED_TRACE(text);
        EXPECT_FALSE(deserializeProject(text, doc, cam));
        EXPECT_EQ(doc.nodes(), before);
    }
}

TEST(Export, AsciiAndBinaryStlSkipHoles)
{
    TempDir dir;
    Document doc;
    doc.add(makeShape("cube"));
    Node hole = shape("cube", {100, 0, 0}, {5, 5, 5});
    hole.hole = true;
    doc.add(hole);

    exportStl(doc.nodes(), dir.path / "a.stl", true);
    std::ifstream ascii(dir.path / "a.stl");
    std::string word;
    int facets = 0;
    double maxX = -1e9;
    while (ascii >> word) {
        if (word == "facet")
            ++facets;
        if (word == "vertex") {
            double x, y, z;
            ascii >> x >> y >> z;
            maxX = std::max(maxX, x);
        }
    }
    EXPECT_EQ(facets, 12);
    EXPECT_NEAR(maxX, 10, 1e-6);

    exportStl(doc.nodes(), dir.path / "b.stl", false);
    EXPECT_EQ(fs::file_size(dir.path / "b.stl"), 84u + 12u * 50u);
}

TEST(Export, StepRoundTripKeepsDimensions)
{
    TempDir dir;
    Document doc;
    doc.add(shape("cylinder", {5, 0, 10}, {20, 20, 20}));
    const fs::path file = dir.path / "c.step";
    exportStep(doc.nodes(), file);

    STEPControl_Reader reader;
    ASSERT_EQ(reader.ReadFile(file.string().c_str()), IFSelect_RetDone);
    reader.TransferRoots();
    const TopoDS_Shape shapeBack = reader.OneShape();
    EXPECT_NEAR(volume(shapeBack), kPi * 100 * 20, 1e-3);
    EXPECT_VEC_NEAR(exactBounds(shapeBack).center(), (Vec3{5, 0, 10}), 1e-6);
}

TEST(Export, NothingToExportIsAnError)
{
    EXPECT_THROW(exportStl({}, "unused.stl", false), GeometryError);
}
