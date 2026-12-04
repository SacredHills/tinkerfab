#include "core/Clay.h"
#include "core/Shaping.h"
#include "core/Threads.h"
#include "core/Textures.h"
#include "core/Import.h"
#include "core/ProjectIO.h"
#include "core/Snapping.h"
#include "core/ThreeMf.h"

#include <STEPControl_Reader.hxx>
#include <gtest/gtest.h>

#include <chrono>
#include <cmath>
#include <fstream>
#include <thread>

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

namespace {
void writeText(const fs::path& path, const std::string& text)
{
    std::ofstream(path, std::ios::binary) << text;
}

// A tetrahedron with legs of 10, as OBJ; `faces` lets a test leave one out.
std::string tetrahedron(int faces = 4)
{
    const char* f[] = {"f 1 3 2\n", "f 1 2 4\n", "f 1 4 3\n", "f 2 3 4\n"};
    std::string s = "v 0 0 0\nv 10 0 0\nv 0 10 0\nv 0 0 10\n";
    for (int i = 0; i < faces; ++i)
        s += f[i];
    return s;
}

Node drill(const Node& target)
{
    Node hole = shape("cylinder", target.position, {6, 6, 60});
    hole.hole = true;
    return hole;
}
} // namespace

TEST(Import, StlBinaryAndTextBecomeSolidsThatCanBeDrilledAndResized)
{
    TempDir dir;
    const auto cube = std::make_shared<Node>(makeShape("cube"));
    for (bool ascii : {false, true}) {
        SCOPED_TRACE(ascii);
        const fs::path file = dir.path / "part.stl";
        exportStl({cube}, file, ascii);
        Node n = importFile(file).node;
        EXPECT_EQ(n.name, "part");
        EXPECT_VEC_NEAR(n.size, (Vec3{20, 20, 20}), 1e-4);
        EXPECT_NEAR(worldBounds(n).min.z, 0, 1e-4);
        EXPECT_TRUE(n.model->watertight);
        EXPECT_TRUE(isValidSolid(worldShape(n)));
        EXPECT_NEAR(nodeVolume(n), 8000, 0.1);

        resizeOnFloor(n, 2, 40, false);
        EXPECT_NEAR(nodeVolume(n), 16000, 0.2);
        EXPECT_NEAR(worldBounds(n).max.z, 40, 1e-4);
        EXPECT_NEAR(localMesh(n).bounds.size().z, 40, 1e-4);

        Document doc;
        const NodeId a = doc.add(n), b = doc.add(drill(n));
        NodeId g = 0;
        const Status s = doc.group({a, b}, GroupOp::Combine, &g);
        ASSERT_TRUE(s) << s.message;
        EXPECT_NEAR(nodeVolume(*doc.find(g)), 16000 - kPi * 9 * 40, 0.5);
    }
}

TEST(Import, UnitsScaleMeshesAndCurvedMeshesStaySolid)
{
    TempDir dir;
    const fs::path file = dir.path / "ball.stl";
    exportStl({std::make_shared<Node>(makeShape("sphere"))}, file, false);
    ImportOptions inches;
    inches.unitMm = 25.4;
    const Node n = importFile(file, inches).node;
    EXPECT_NEAR(n.size.x, 20 * 25.4, 1);
    EXPECT_TRUE(n.model->watertight);
    EXPECT_TRUE(isValidSolid(worldShape(importFile(file).node)));
}

TEST(Import, MeshesWithGapsAreKeptButCannotBeDrilled)
{
    TempDir dir;
    writeText(dir.path / "open.obj", tetrahedron(3));
    const ImportResult r = importFile(dir.path / "open.obj");
    EXPECT_FALSE(r.node.model->watertight);
    EXPECT_FALSE(r.note.empty());
    Document doc;
    const NodeId a = doc.add(r.node), b = doc.add(drill(r.node));
    EXPECT_FALSE(doc.group({a, b}, GroupOp::Combine));
    EXPECT_EQ(doc.nodes().size(), 2u);
    exportStl({std::make_shared<Node>(r.node)}, dir.path / "out.stl", false);
    EXPECT_EQ(fs::file_size(dir.path / "out.stl"), 84u + 3 * 50);
}

TEST(Import, ObjAndInsideOutMeshes)
{
    TempDir dir;
    writeText(dir.path / "t.obj", tetrahedron());
    EXPECT_NEAR(nodeVolume(importFile(dir.path / "t.obj").node), 1000.0 / 6, 1e-3);
    writeText(dir.path / "in.obj", "v 0 0 0\nv 10 0 0\nv 0 10 0\nv 0 0 10\n"
                                   "f 1 2 3\nf 1 4 2\nf 1 3 4\nf 2 4 3\n");
    const Node n = importFile(dir.path / "in.obj").node;
    EXPECT_TRUE(isValidSolid(worldShape(n)));
    EXPECT_NEAR(nodeVolume(n), 1000.0 / 6, 1e-3);
}

TEST(Import, StepKeepsExactGeometry)
{
    TempDir dir;
    const fs::path file = dir.path / "c.step";
    exportStep({std::make_shared<Node>(makeShape("cylinder"))}, file);
    const Node n = importFile(file).node;
    EXPECT_VEC_NEAR(n.size, (Vec3{20, 20, 20}), 1e-3);
    EXPECT_NEAR(nodeVolume(n), kPi * 100 * 20, 1e-3);
}

TEST(Import, SvgOutlinesAreExtrudedWithTheirHoles)
{
    TempDir dir;
    const std::string head = "<svg xmlns='http://www.w3.org/2000/svg' width='40mm' "
                             "height='20mm' viewBox='0 0 40 20'>";
    const double ring = 800 - kPi * 25;
    const std::pair<const char*, double> drawings[] = {
        // even-odd rectangle with a circular hole made of arcs
        {"<path fill-rule='evenodd' d='M0 0H40V20H0Z M15 10a5 5 0 1 0 10 0a5 5 0 1 0-10 0z'/>",
         ring},
        // laser-cutter style: outlines only, as separate elements
        {"<g fill='none' stroke='black'><rect width='40' height='20'/>"
         "<circle cx='20' cy='10' r='5'/></g>",
         ring},
        // outlines that stop a hair short of their start, as exporters often write
        {"<path d='M0 0H40V20H0L0.00001 0.00002Z'/>", 800},
        {"<path d='M0 0H40V20H0L0 0.0004'/>", 800},
        // two overlapping shapes join into one
        {"<rect width='30' height='20'/><rect x='10' width='30' height='20'/>", 800},
        {"<g transform='scale(2)'><polygon points='0,0 20,0 0,10'/></g>", 400},
    };
    for (const auto& [body, area] : drawings) {
        SCOPED_TRACE(body);
        writeText(dir.path / "d.svg", head + body + "</svg>");
        const Node n = importFile(dir.path / "d.svg").node;
        EXPECT_NEAR(n.size.x, 40, 1e-2);
        EXPECT_NEAR(n.size.y, 20, 1e-2);
        EXPECT_NEAR(n.size.z, 3, 1e-6);
        EXPECT_TRUE(isValidSolid(worldShape(n)));
        EXPECT_NEAR(nodeVolume(n), area * 3, area * 3 * 2e-3);
    }
    // The drawing is not mirrored: the wide end of this triangle is at the back.
    writeText(dir.path / "d.svg", head + "<polygon points='0,0 40,0 20,20'/></svg>");
    const Node triangle = importFile(dir.path / "d.svg").node;
    const Mesh& mesh = localMesh(triangle);
    for (size_t i = 0; i < mesh.positions.size(); i += 3)
        if (std::abs(mesh.positions[i]) > 19) {
            EXPECT_GT(mesh.positions[i + 1], 9);
        }
}

TEST(Import, ImportedShapesSurviveSaveAndLoad)
{
    TempDir dir;
    writeText(dir.path / "t.obj", tetrahedron());
    writeText(dir.path / "d.svg", "<svg xmlns='http://www.w3.org/2000/svg' width='10mm' "
                                  "height='10mm'><circle cx='5mm' cy='5mm' r='5mm'/></svg>");
    Document doc, loaded;
    doc.add(importFile(dir.path / "t.obj").node);
    doc.add(importFile(dir.path / "d.svg").node);
    CameraState camera;
    const Status s = deserializeProject(serializeProject(doc, camera), loaded, camera);
    ASSERT_TRUE(s) << s.message;
    ASSERT_EQ(loaded.nodes().size(), 2u);
    for (size_t i = 0; i < 2; ++i) {
        EXPECT_VEC_NEAR(loaded.nodes()[i]->size, doc.nodes()[i]->size, 1e-4);
        EXPECT_NEAR(nodeVolume(*loaded.nodes()[i]), nodeVolume(*doc.nodes()[i]), 1e-3);
    }
}

TEST(Import, BadFilesAreRefusedWithAMessage)
{
    TempDir dir;
    for (const char* name : {"a.stl", "a.obj", "a.step", "a.svg", "a.dxf"}) {
        SCOPED_TRACE(name);
        writeText(dir.path / name, "this is not a model");
        EXPECT_THROW(importFile(dir.path / name), GeometryError);
    }
    EXPECT_THROW(importFile(dir.path / "missing.stl"), GeometryError);
    writeText(dir.path / "bad.obj", "v 0 0 0\nf 1 2 3\n");
    EXPECT_THROW(importFile(dir.path / "bad.obj"), GeometryError);
}

namespace {
std::vector<Vec3> ofKind(const Node& n, SnapKind kind)
{
    std::vector<Vec3> out;
    for (const SnapPoint& s : placedPoints(n, outlinePoints(localMesh(n))))
        if (s.kind == kind)
            out.push_back(s.position);
    return out;
}
} // namespace

TEST(Snapping, BoxesOfferCornersMidpointsAndFaceCentres)
{
    const Node box = shape("box", {5, 0, 10}, {40, 30, 20});
    EXPECT_EQ(ofKind(box, SnapKind::Corner).size(), 8u);
    EXPECT_EQ(ofKind(box, SnapKind::Midpoint).size(), 12u);
    EXPECT_EQ(ofKind(box, SnapKind::FaceCentre).size(), 6u);
    for (const Vec3& c : ofKind(box, SnapKind::Corner)) {
        EXPECT_NEAR(std::abs(c.x - 5), 20, 1e-4);
        EXPECT_NEAR(std::abs(c.y), 15, 1e-4);
        EXPECT_NEAR(std::abs(c.z - 10), 10, 1e-4);
    }
}

TEST(Snapping, CylindersOfferTheirCircleCentresAndNoSeamPoints)
{
    const Node c = shape("cylinder", {5, 7, 10}, {20, 20, 20});
    const auto centres = ofKind(c, SnapKind::Centre);
    ASSERT_EQ(centres.size(), 2u);
    for (const Vec3& p : centres) {
        EXPECT_NEAR(p.x, 5, 0.01);
        EXPECT_NEAR(p.y, 7, 0.01);
        EXPECT_NEAR(std::abs(p.z - 10), 10, 0.01);
    }
    EXPECT_TRUE(ofKind(c, SnapKind::Corner).empty());
    EXPECT_TRUE(ofKind(c, SnapKind::Midpoint).empty());
}

TEST(Snapping, AlignmentPicksTheNearestEdgeOrCentreWithinReach)
{
    Bounds moving, still;
    moving.add(Vec3{10.6, 0, 0});
    moving.add(Vec3{30.6, 10, 10});
    still.add(Vec3{-10, 0, 0});
    still.add(Vec3{10, 10, 10});
    const auto snap = alignSnap(moving, {still}, 0, 1.0);
    ASSERT_TRUE(snap);
    EXPECT_NEAR(snap->shift, -0.6, 1e-9);
    EXPECT_NEAR(snap->value, 10, 1e-9);
    EXPECT_FALSE(alignSnap(moving, {still}, 0, 0.5));
}

TEST(ThreeMf, ExportAndImportKeepObjectsPlacesAndShapes)
{
    TempDir dir;
    Node ball = shape("sphere", {40, 5, 10}, {20, 20, 20});
    ball.name = "Ball <&>";
    Node hole = shape("cube", {}, {5, 5, 5});
    hole.hole = true;
    export3mf({std::make_shared<Node>(shape("box", {-10, 0, 6}, {30, 20, 12})),
               std::make_shared<Node>(ball), std::make_shared<Node>(hole)},
              dir.path / "two.3mf");
    const ImportResult r = importFile(dir.path / "two.3mf");
    ASSERT_EQ(r.others.size(), 1u);
    const Node &box = r.node, &sphere = r.others[0];
    EXPECT_EQ(sphere.name, "Ball <&>");
    EXPECT_VEC_NEAR(box.size, (Vec3{30, 20, 12}), 1e-3);
    EXPECT_VEC_NEAR(sphere.position - box.position, (Vec3{50, 5, 4}), 0.05);
    EXPECT_NEAR(std::min(worldBounds(box).min.z, worldBounds(sphere).min.z), 0, 1e-3);
    EXPECT_TRUE(box.model->watertight);
    EXPECT_TRUE(sphere.model->watertight);
    EXPECT_NEAR(nodeVolume(box), 30 * 20 * 12, 0.5);

    // An imported mesh can be exported again, mirrored, without turning inside out.
    Node mirrored = box;
    mirrored.scale.x = -1;
    export3mf({std::make_shared<Node>(mirrored)}, dir.path / "again.3mf");
    EXPECT_NEAR(nodeVolume(importFile(dir.path / "again.3mf").node), 30 * 20 * 12, 0.5);
}

// Slicers such as Bambu Studio keep each object in its own file inside the package.
TEST(ThreeMf, ComponentsInOtherFilesUnitsAndTransforms)
{
    TempDir dir;
    const std::string part =
        "<model unit='inch'><resources><object id='1' type='model'><mesh><vertices>"
        "<vertex x='0' y='0' z='0'/><vertex x='1' y='0' z='0'/><vertex x='0' y='1' z='0'/>"
        "<vertex x='0' y='0' z='1'/></vertices><triangles>"
        "<triangle v1='0' v2='2' v3='1'/><triangle v1='0' v2='1' v3='3'/>"
        "<triangle v1='0' v2='3' v3='2'/><triangle v1='1' v2='2' v3='3'/>"
        "</triangles></mesh></object></resources></model>";
    const std::string root =
        "<model unit='inch' xmlns:p='x'><resources><object id='5'><components>"
        "<component p:path='/3D/Objects/part.model' objectid='1' "
        "transform='2 0 0 0 1 0 0 0 1 0 0 0'/></components></object></resources>"
        "<build><item objectid='5' transform='0 1 0 -1 0 0 0 0 1 0 0 0'/></build></model>";
    writeText(dir.path / "p.3mf", writeZip({{"3D/3dmodel.model", root},
                                           {"3D/Objects/part.model", part}}));
    const Node n = importFile(dir.path / "p.3mf").node;
    // Stretched twice in X, then turned a quarter: the long side ends up along Y.
    EXPECT_VEC_NEAR(n.size, (Vec3{25.4, 50.8, 25.4}), 1e-3);
    EXPECT_NEAR(nodeVolume(n), 25.4 * 50.8 * 25.4 / 6, 0.1);
}

TEST(ThreeMf, BadPackagesAreRefused)
{
    TempDir dir;
    const std::string loop =
        "<model><resources><object id='1'><components><component objectid='1'/>"
        "</components></object></resources><build><item objectid='1'/></build></model>";
    const std::string bad[] = {"not a zip", writeZip({{"readme.model", "x"}}),
                               writeZip({{"3D/3dmodel.model", "<model><build/></model>"}}),
                               writeZip({{"3D/3dmodel.model", loop}})};
    for (const std::string& data : bad) {
        writeText(dir.path / "b.3mf", data);
        EXPECT_THROW(importFile(dir.path / "b.3mf"), GeometryError);
    }
    std::string cut = writeZip({{"3D/3dmodel.model", loop}});
    cut.erase(10, 20);
    writeText(dir.path / "b.3mf", cut);
    EXPECT_THROW(importFile(dir.path / "b.3mf"), GeometryError);
}

TEST(Grouping, BuildingOnAnotherThreadNeverTouchesTheLiveObjects)
{
    Document doc;
    const NodeId a = doc.add(shape("cube", {0, 0, 10}, {20, 20, 20}));
    Node pin = shape("cylinder", {0, 0, 10}, {6, 6, 40});
    pin.hole = true;
    const NodeId b = doc.add(pin);
    const auto before = doc.nodes();

    PendingGroup pending;
    ASSERT_TRUE(doc.planGroup({a, b}, GroupOp::Combine, pending));
    for (size_t i = 0; i < before.size(); ++i)
        EXPECT_NE(pending.group->children[i], before[i]);
    Status built;
    std::thread([&] { built = Document::buildGroup(pending); }).join();
    ASSERT_TRUE(built) << built.message;
    EXPECT_EQ(doc.nodes(), before) << "nothing changes until it is committed";

    // Editing a member meanwhile voids the result.
    ASSERT_TRUE(doc.edit({a}, [](Node& n) { n.position.x = 1; }));
    EXPECT_FALSE(doc.commitGroup(pending));
    EXPECT_EQ(doc.nodes().size(), 2u);
    doc.undo();
    NodeId g = 0;
    ASSERT_TRUE(doc.commitGroup(pending, &g));
    EXPECT_NEAR(nodeVolume(*doc.find(g)), 8000 - kPi * 9 * 20, 1e-3);
}

TEST(Split, PiecesAddUpAndStayWhereTheyWere)
{
    TempDir dir;
    Document doc;
    const NodeId box = doc.add(shape("box", {10, 0, 6}, {40, 20, 12}));
    const NodeId distant = doc.add(shape("cube", {100, 0, 10}, {20, 20, 20}));
    std::vector<NodeId> upper;
    const Status s = doc.split({box, distant}, 0, 0.0, &upper);
    ASSERT_TRUE(s) << s.message;
    ASSERT_EQ(doc.nodes().size(), 3u); // the far cube is untouched
    ASSERT_EQ(upper.size(), 1u);
    const Node &low = *doc.nodes()[0], &high = *doc.nodes()[1];
    EXPECT_NEAR(nodeVolume(low), 10 * 20 * 12, 1e-3);
    EXPECT_NEAR(nodeVolume(high), 30 * 20 * 12, 1e-3);
    EXPECT_NEAR(worldBounds(low).min.x, -10, 1e-6);
    EXPECT_NEAR(worldBounds(low).max.x, 0, 1e-6);
    EXPECT_NEAR(worldBounds(high).max.x, 30, 1e-6);
    EXPECT_EQ(high.id, upper[0]);

    // Pieces survive saving, including from a file name with accents.
    const fs::path file = dir.path / fs::path(u8"pi\u00e8ces.cadproj");
    CameraState camera;
    ASSERT_TRUE(saveProject(doc, camera, file));
    Document loaded;
    ASSERT_TRUE(loadProject(file, loaded, camera));
    EXPECT_NEAR(nodeVolume(*loaded.nodes()[1]), nodeVolume(high), 1e-3);

    doc.undo();
    EXPECT_EQ(doc.nodes().size(), 2u);
    EXPECT_FALSE(doc.split({box}, 0, 200.0)) << "the cut misses";
    EXPECT_FALSE(doc.split({}, 0, 0.0));
}

TEST(Split, CurvedAndImportedShapesCanBeCut)
{
    TempDir dir;
    Document doc;
    const NodeId ball = doc.add(shape("sphere", {0, 0, 10}, {20, 20, 20}));
    ASSERT_TRUE(doc.split({ball}, 2, 10.0));
    for (const auto& n : doc.nodes())
        EXPECT_NEAR(nodeVolume(*n), 2.0 / 3 * kPi * 1000, 0.1);

    exportStl({std::make_shared<Node>(makeShape("cube"))}, dir.path / "c.stl", false);
    const NodeId mesh = doc.add(importFile(dir.path / "c.stl").node);
    const Status s = doc.split({mesh}, 1, 5.0);
    ASSERT_TRUE(s) << s.message;
}

TEST(Export, ObjCanBeReadBackWithColoursBeside)
{
    TempDir dir;
    Node a = shape("box", {0, 0, 6}, {30, 20, 12});
    a.name = "My box";
    exportObj({std::make_shared<Node>(a),
               std::make_shared<Node>(shape("cylinder", {40, 0, 10}, {20, 20, 20}))},
              dir.path / "two parts.obj");
    EXPECT_TRUE(fs::exists(dir.path / "two_parts.mtl"));
    const Node n = importFile(dir.path / "two parts.obj").node;
    EXPECT_TRUE(n.model->watertight);
    EXPECT_NEAR(n.size.x, 65, 0.05);
    EXPECT_NEAR(nodeVolume(n), 7200 + kPi * 100 * 20, 20);
}

TEST(Import, StepWithAnAccentedFileName)
{
    TempDir dir;
    const fs::path file = dir.path / fs::path(u8"pi\u00e8ce.step");
    exportStep({std::make_shared<Node>(makeShape("cube"))}, file);
    EXPECT_NEAR(nodeVolume(importFile(file).node), 8000, 1e-3);
}

TEST(Threads, ScrewsNutsAndHolesAreWatertightSolidsOfTheRightSize)
{
    for (const ThreadPreset& p : threadPresets())
        for (int type = 0; type < 3; ++type)
            for (int head = 0; head < 4; ++head) {
                if (type != 0 && head != 0)
                    continue;
                ThreadSpec s;
                s.type = ThreadSpec::Type(type);
                s.head = ThreadSpec::Head(head);
                s.diameter = p.diameter;
                s.pitch = p.pitch;
                s.length = p.diameter * 2.5;
                standardHead(s, p.flats);
                const Node n = makeThreadNode(s);
                EXPECT_TRUE(n.model->watertight) << p.name << ' ' << type << ' ' << head;
                EXPECT_NEAR(worldBounds(n).min.z, 0, 1e-4);
                EXPECT_EQ(n.hole, type == 2);
                if (type == 2) {
                    EXPECT_NEAR(n.size.x, p.diameter + 2 * s.gap, 0.05) << p.name;
                }
            }
}

TEST(Threads, VolumeFitsBetweenCoreAndOuterCylinderAndCombines)
{
    ThreadSpec s;
    s.head = ThreadSpec::Head::None;
    s.type = ThreadSpec::Type::Hole;
    s.gap = 0;
    Node rod = makeThreadNode(s);
    const double minor = 3 - 0.5413;
    const double v = nodeVolume(rod);
    EXPECT_GT(v, kPi * minor * minor * 20);
    EXPECT_LT(v, kPi * 9 * 20);

    s.leftHand = true;
    EXPECT_NEAR(nodeVolume(makeThreadNode(s)), v, v * 0.002);

    // Tapping a hole through a block.
    Document doc;
    s.leftHand = false;
    s.length = 14;
    Node tap = makeThreadNode(s);
    tap.position.z = 5;
    const NodeId a = doc.add(shape("box", {0, 0, 5}, {20, 20, 10}));
    const NodeId b = doc.add(tap);
    NodeId group = 0;
    const Status ok = doc.group({a, b}, GroupOp::Combine, &group);
    ASSERT_TRUE(ok) << ok.message;
    const double removed = 4000 - nodeVolume(*doc.find(group));
    EXPECT_GT(removed, kPi * minor * minor * 10);
    EXPECT_LT(removed, kPi * 9 * 10);
}

TEST(Threads, ImpossibleSizesAreRefusedAndSettingsSurviveSaving)
{
    ThreadSpec s;
    s.pitch = 5;
    EXPECT_THROW(makeThreadNode(s), GeometryError);
    s = {};
    s.type = ThreadSpec::Type::Nut;
    s.headWidth = 6;
    EXPECT_THROW(makeThreadNode(s), GeometryError);
    s.headWidth = 10;
    s.length = 5;

    TempDir dir;
    Document doc, loaded;
    doc.add(makeThreadNode(s));
    CameraState camera;
    ASSERT_TRUE(saveProject(doc, camera, dir.path / "n.cadproj"));
    ASSERT_TRUE(loadProject(dir.path / "n.cadproj", loaded, camera));
    ASSERT_TRUE(loaded.nodes()[0]->thread);
    EXPECT_EQ(*loaded.nodes()[0]->thread, s);
}

TEST(Shaping, RoundingAndBevellingEdgesRemovesMaterial)
{
    const Node cube = shape("cube", {0, 0, 10}, {20, 20, 20});
    const auto edges = sharpEdges(cube);
    ASSERT_EQ(edges.size(), 12u);
    const Node bevel = finishEdges(cube, {edges[0].index}, 4, true);
    EXPECT_NEAR(nodeVolume(bevel), 8000 - 8 * 20, 1e-3);
    const Node round = finishEdges(cube, {edges[0].index}, 4, false);
    EXPECT_NEAR(nodeVolume(round), 8000 - (16 - kPi * 4) * 20, 1e-3);
    EXPECT_NEAR(worldBounds(round).min.z, 0, 1e-6);

    std::vector<int> all;
    for (const auto& e : edges)
        all.push_back(e.index);
    EXPECT_LT(nodeVolume(finishEdges(cube, all, 3, false)), 8000);
    EXPECT_THROW(finishEdges(cube, all, 15, false), GeometryError);
    EXPECT_THROW(finishEdges(cube, {}, 1, false), GeometryError);

    // A cylinder has two rims; its seam is not an edge to the person.
    EXPECT_EQ(sharpEdges(shape("cylinder", {0, 0, 10}, {20, 20, 20})).size(), 2u);
}

TEST(Shaping, HollowingLeavesAWallOfTheAskedThickness)
{
    const Node cube = shape("cube", {0, 0, 10}, {20, 20, 20});
    EXPECT_NEAR(nodeVolume(hollowed(cube, 2, OpenSide::Top)), 8000 - 16 * 16 * 18, 1e-2);
    EXPECT_NEAR(nodeVolume(hollowed(cube, 2, OpenSide::None)), 8000 - 16 * 16 * 16, 1e-2);
    for (int side = 1; side <= 6; ++side)
        EXPECT_NEAR(nodeVolume(hollowed(cube, 1, OpenSide(side))), 8000 - 18 * 18 * 19, 1e-2);
    const Node can = hollowed(shape("cylinder", {0, 0, 10}, {20, 20, 20}), 2, OpenSide::Top);
    EXPECT_NEAR(nodeVolume(can), kPi * (100 * 20 - 64 * 18), 0.1);
    EXPECT_THROW(hollowed(cube, 10, OpenSide::Top), GeometryError);
    EXPECT_THROW(hollowed(shape("sphere", {0, 0, 10}, {20, 20, 20}), 2, OpenSide::Top),
                 GeometryError);
}

TEST(Shaping, PatternsPlaceCopiesInRowsAndCircles)
{
    const auto cube = std::make_shared<Node>(shape("cube", {0, 0, 10}, {20, 20, 20}));
    PatternSpec grid;
    grid.countX = 3;
    grid.countY = 2;
    auto copies = patternCopies({cube}, grid);
    ASSERT_EQ(copies.size(), 5u);
    EXPECT_NEAR(copies.back().position.x, 60, 1e-9);
    EXPECT_NEAR(copies.back().position.y, 30, 1e-9);

    PatternSpec circle;
    circle.circle = true;
    circle.count = 4;
    circle.radius = 30;
    copies = patternCopies({cube}, circle);
    ASSERT_EQ(copies.size(), 3u);
    EXPECT_NEAR(copies[1].position.x, -60, 1e-9); // opposite, around (-30, 0)
    EXPECT_NEAR(std::abs(copies[1].rotation.z), 180, 1e-9);

    grid.countX = 500;
    EXPECT_THROW(patternCopies({cube}, grid), GeometryError);
}

TEST(Sketch, ExtrudesWithHolesAndSpins)
{
    auto rectangle = [](double x0, double y0, double x1, double y1) {
        const std::array<std::array<double, 2>, 5> c{
            {{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}, {x0, y0}}};
        Outline o{c[0]};
        for (int i = 1; i < 5; ++i)
            for (int k = 1; k <= 3; ++k)
                o.push_back({c[i - 1][0] + (c[i][0] - c[i - 1][0]) * k / 3,
                             c[i - 1][1] + (c[i][1] - c[i - 1][1]) * k / 3});
        return o;
    };
    // The same direction for both: even-odd still makes the inner one a hole.
    const auto frame =
        makeExtrudedModel({{rectangle(0, 0, 20, 20), rectangle(5, 5, 15, 15)}}, 4, true);
    EXPECT_NEAR(volume(frame->brep), 300 * 4, 1e-3);
    const auto ring = makeRevolvedModel({rectangle(10, 0, 12, 5)}, 360);
    EXPECT_NEAR(volume(ring->brep), kPi * (144 - 100) * 5, 1e-2);
    EXPECT_NEAR(ring->size.x, 24, 1e-6);
    EXPECT_NEAR(ring->size.z, 5, 1e-6);
    const auto half = makeRevolvedModel({rectangle(0, 0, 10, 5)}, 180);
    EXPECT_NEAR(volume(half->brep), kPi * 100 * 5 / 2, 1e-2);
    EXPECT_THROW(makeRevolvedModel({rectangle(-5, 0, 5, 5)}, 360), GeometryError);
}

TEST(Threads, ANutSitsOnItsScrewWithoutTouching)
{
    ThreadSpec s;
    s.head = ThreadSpec::Head::None;
    s.length = 8;
    Document doc;
    const NodeId screw = doc.add(makeThreadNode(s));
    s.type = ThreadSpec::Type::Nut;
    s.length = 5;
    s.headWidth = 10;
    Node nut = makeThreadNode(s);
    nut.position.z += 2; // two whole turns up the rod
    const NodeId id = doc.add(nut);
    NodeId overlap = 0;
    const Status met = doc.group({screw, id}, GroupOp::Intersect, &overlap);
    // The pointed lead-in at the rod's ends may be the only thing in common.
    if (met) {
        EXPECT_LT(nodeVolume(*doc.find(overlap)), 0.05);
    }
}

TEST(Clay, ShapesMeltIntoOneClosedSkinAndHolesCarveIt)
{
    const auto a = std::make_shared<Node>(shape("sphere", {0, 0, 10}, {20, 20, 20}));
    const auto b = std::make_shared<Node>(shape("sphere", {0, 0, 24}, {14, 14, 14}));
    const Node hard = makeClayNode(blendClay({a, b}, 0, 64));
    const Node soft = makeClayNode(blendClay({a, b}, 6, 64));
    ASSERT_TRUE(hard.model->watertight);
    ASSERT_TRUE(soft.model->watertight);
    EXPECT_NEAR(worldBounds(hard).min.z, 0, 0.4);
    EXPECT_NEAR(worldBounds(hard).max.z, 31, 0.4);
    const double balls = 4.0 / 3 * kPi * (1000 + 343);
    EXPECT_NEAR(nodeVolume(hard), balls, balls * 0.04);
    EXPECT_GT(nodeVolume(soft), nodeVolume(hard) + 50) << "softness fills the neck";

    auto hole = shape("cylinder", {0, 0, 10}, {6, 6, 40});
    hole.hole = true;
    const Node drilled = makeClayNode(blendClay({a, std::make_shared<Node>(hole)}, 0, 64));
    EXPECT_TRUE(drilled.model->watertight);
    EXPECT_LT(nodeVolume(drilled), 4.0 / 3 * kPi * 1000 - 400);

    // Awkward shapes: touching corners, thin parts, many crossings.
    for (int detail : {24, 40, 96}) {
        const auto c = std::make_shared<Node>(shape("torus", {0, 0, 4}, {30, 30, 8}));
        const auto d = std::make_shared<Node>(shape("cube", {17, 17, 10}, {10, 10, 10}));
        const auto e = std::make_shared<Node>(shape("cube", {27, 27, 20}, {10, 10, 10}));
        EXPECT_TRUE(makeClayNode(blendClay({c, d, e}, 0, detail)).model->watertight) << detail;
    }
    EXPECT_THROW(blendClay({std::make_shared<Node>(hole)}, 1, 64), GeometryError);
}

TEST(Clay, BrushesShapeTheSkinSymmetricallyAndItSaves)
{
    const auto ball = std::make_shared<Node>(shape("sphere", {0, 0, 10}, {20, 20, 20}));
    ClaySculpt sculpt(clayOf(makeClayNode(blendClay({ball}, 0, 64))));
    const double before = nodeVolume(makeClayNode(sculpt.mesh()));

    const auto hit = sculpt.raycast({6, -100, 10}, {0, 1, 0});
    ASSERT_TRUE(hit);
    EXPECT_NEAR(hit->point.y, -8, 0.3);
    sculpt.setMirror(0.0);
    for (int i = 0; i < 8; ++i)
        sculpt.dab(Brush::Pull, hit->point, 4, 0.8);
    Node pulled = makeClayNode(sculpt.mesh());
    EXPECT_TRUE(pulled.model->watertight);
    EXPECT_GT(nodeVolume(pulled), before + 10);
    const auto left = sculpt.raycast({-6, -100, 10}, {0, 1, 0});
    const auto right = sculpt.raycast({6, -100, 10}, {0, 1, 0});
    ASSERT_TRUE(left && right);
    EXPECT_LT(right->point.y, -9);
    EXPECT_NEAR(left->point.y, right->point.y, 0.15);

    for (Brush b : {Brush::Push, Brush::Puff, Brush::Smooth, Brush::Flatten})
        sculpt.dab(b, hit->point, 5, 0.5);
    sculpt.setMirror(std::nullopt);
    sculpt.beginGrab({0, 0, 20}, 6);
    sculpt.grab({0, 0, 5});
    pulled = makeClayNode(sculpt.mesh());
    EXPECT_NEAR(worldBounds(pulled).max.z, 25, 0.5);
    EXPECT_TRUE(pulled.model->watertight);

    TempDir dir;
    Document doc, loaded;
    doc.add(pulled);
    CameraState camera;
    ASSERT_TRUE(saveProject(doc, camera, dir.path / "c.cadproj"));
    ASSERT_TRUE(loadProject(dir.path / "c.cadproj", loaded, camera));
    EXPECT_TRUE(loaded.nodes()[0]->clay);
    EXPECT_NEAR(nodeVolume(*loaded.nodes()[0]), nodeVolume(pulled), 0.01);
}

TEST(Clay, ASmallBrushMakesTheSkinFinerAndKeepsItClosed)
{
    const auto ball = std::make_shared<Node>(shape("sphere", {0, 0, 20}, {40, 40, 40}));
    const ClayMesh coarse = clayOf(makeClayNode(blendClay({ball}, 0, 24))); // ~1.7 mm cells
    const auto front = [](const ClaySculpt& s, double x, double z) {
        const auto hit = s.raycast({x, -100, z}, {0, 1, 0});
        return hit ? hit->point.y : 0.0;
    };

    // A brush much smaller than the triangles still has something to shape.
    ClaySculpt plain(coarse), fine(coarse);
    plain.setAddDetail(false);
    const double before = front(fine, 0.2, 20.3);
    for (ClaySculpt* s : {&plain, &fine})
        for (int i = 0; i < 8; ++i)
            s->dab(Brush::Pull, {0.2, before, 20.3}, 0.8, 1);
    EXPECT_EQ(plain.mesh().triangles.size(), coarse.triangles.size());
    EXPECT_GT(fine.mesh().triangles.size(), coarse.triangles.size());
    EXPECT_LT(front(fine, 0.2, 20.3), before - 0.3) << "a bump rose";
    EXPECT_NEAR(front(fine, 4, 20), front(plain, 4, 20), 0.05) << "only there";
    EXPECT_TRUE(makeClayNode(fine.mesh()).model->watertight);
    // The detail stays local, and splitting alone keeps the ball its shape.
    EXPECT_LT(fine.mesh().triangles.size(), coarse.triangles.size() + 3000);
    const Node split = makeClayNode(fine.mesh());
    EXPECT_NEAR(nodeVolume(split), nodeVolume(makeClayNode(coarse)), 15);

    // No slivers: every new triangle keeps reasonable corners.
    const ClayMesh& m = fine.mesh();
    const auto at = [&](std::uint32_t i) {
        return Vec3{m.vertices[3 * i], m.vertices[3 * i + 1], m.vertices[3 * i + 2]};
    };
    const auto worst = [&](const ClayMesh& mesh) {
        double least = 1e9;
        for (std::size_t t = coarse.triangles.size(); t < mesh.triangles.size(); t += 3) {
            const Vec3 a = at(mesh.triangles[t]), b = at(mesh.triangles[t + 1]),
                       c = at(mesh.triangles[t + 2]);
            const double sides = dot(b - a, b - a) + dot(c - b, c - b) + dot(a - c, a - c);
            least = std::min(least, 2 * std::sqrt(3) * length(cross(b - a, c - a)) / sides);
        }
        return least; // 1 for equilateral, 0 for flat
    };
    EXPECT_GT(worst(m), 0.1);

    // Grabbing splits what it stretches.
    fine.beginGrab({0, 0, 40}, 3);
    fine.grab({0, 0, 8});
    const auto held = fine.mesh().triangles.size();
    fine.endGrab();
    EXPECT_GT(fine.mesh().triangles.size(), held);
    EXPECT_TRUE(makeClayNode(fine.mesh()).model->watertight);
}

TEST(Clay, CreaseCutsRidgeRaisesAndPinchGathers)
{
    const auto cube = std::make_shared<Node>(shape("sphere", {0, 0, 20}, {40, 40, 40}));
    const ClayMesh start = clayOf(makeClayNode(blendClay({cube}, 0, 64)));
    const auto depth = [](const ClaySculpt& s, double z) {
        const auto hit = s.raycast({0, -100, z}, {0, 1, 0});
        return hit ? hit->point.y : 0.0;
    };
    const auto apply = [&](Brush brush) {
        ClaySculpt s(start);
        for (double x = -6; x <= 6; x += 0.5)
            for (int i = 0; i < 3; ++i)
                s.dab(brush, s.nearest({x, -20, 20}), 2, 0.7);
        EXPECT_TRUE(makeClayNode(s.mesh()).model->watertight);
        return s;
    };
    const ClaySculpt creased = apply(Brush::Crease), raised = apply(Brush::Ridge),
                     pinched = apply(Brush::Pinch);
    EXPECT_GT(depth(creased, 20), -19.5) << "a groove";
    EXPECT_NEAR(depth(creased, 24), depth(ClaySculpt(start), 24), 0.1) << "a narrow one";
    EXPECT_LT(depth(raised, 20), -20.5) << "a ridge";
    EXPECT_NEAR(depth(pinched, 20), -20, 0.6) << "pinching does not raise or dig much";
}

TEST(Groups, KeepingPartsTakesAnyDetailAndLosesNothing)
{
    Document doc;
    // A closed skin far above the welding limit, and a small red box beside it.
    Node ball = makeShape("sphere");
    ClayMesh skin = blendClay({std::make_shared<Node>(ball)}, 0, 150);
    ASSERT_GT(skin.triangles.size() / 3, kMaxBooleanTriangles);
    Node clay = makeClayNode(skin);
    clay.color = {0.1f, 0.2f, 0.9f};
    Node box = makeShape("cube");
    box.position.x = 30;
    box.color = {0.9f, 0.1f, 0.1f};
    const NodeId a = doc.add(clay), b = doc.add(box);

    EXPECT_TRUE(doc.mustKeepParts({a, b}));
    EXPECT_FALSE(doc.group({a, b}, GroupOp::Combine));
    NodeId g = 0;
    const Status s = doc.group({a, b}, GroupOp::Keep, &g);
    ASSERT_TRUE(s) << s.message;
    NodePtr group = doc.find(g);
    EXPECT_EQ(group->children.size(), 2u);
    EXPECT_NEAR(worldBounds(*group).max.x, 40, 0.1);
    EXPECT_NEAR(worldBounds(*group).min.x, -10, 0.5);
    EXPECT_TRUE(intersectRay(*group, {30, 0, 100}, {0, 0, -1}));
    EXPECT_FALSE(intersectRay(*group, {15, 0, 100}, {0, 0, -1}));

    // Move, turn and stretch it as one; every part follows.
    ASSERT_TRUE(doc.edit({g}, [](Node& n) {
        n.position.x += 100;
        n.rotation.z = 90;
    }));
    EXPECT_NEAR(worldBounds(*doc.find(g)).size().y, 50, 0.6);

    const auto dir = std::filesystem::temp_directory_path() / "tinkerfab_keep";
    std::filesystem::create_directories(dir);
    exportObj(doc.nodes(), dir / "kept.obj");
    std::ifstream mtl(dir / "kept.mtl");
    const std::string colours{std::istreambuf_iterator<char>(mtl), {}};
    EXPECT_NE(colours.find("newmtl colour2"), std::string::npos);
    EXPECT_NO_THROW(export3mf(doc.nodes(), dir / "kept.3mf"));
    EXPECT_NO_THROW(exportStl({std::make_shared<Node>(box)}, dir / "box.stl", false));

    CameraState camera;
    ASSERT_TRUE(saveProject(doc, camera, dir / "kept.cadproj"));
    Document again;
    ASSERT_TRUE(loadProject(dir / "kept.cadproj", again, camera));
    ASSERT_EQ(again.nodes().size(), 1u);
    EXPECT_TRUE(again.nodes()[0]->keepsParts());

    // Painting the group paints its parts; ungrouping gives them back.
    ASSERT_TRUE(doc.edit({g}, [](Node& n) { n.color = {0, 1, 0}; }));
    std::vector<NodeId> released;
    ASSERT_TRUE(doc.ungroup(g, &released));
    ASSERT_EQ(released.size(), 2u);
    for (NodeId id : released)
        EXPECT_EQ(doc.find(id)->color, (Color{0, 1, 0}));
    EXPECT_NEAR(worldBounds(*doc.find(released[1])).center().y -
                    worldBounds(*doc.find(released[0])).center().y,
                30, 0.1);
}

TEST(Groups, AKeptGroupCanStillBeWeldedWhenItsPartsAllow)
{
    Document doc;
    Node a = makeShape("cube"), b = makeShape("cube");
    b.position.x = 10;
    Node hole = makeShape("cube");
    hole.hole = true;
    hole.position.x = -10;
    NodeId kept = 0, welded = 0;
    ASSERT_TRUE(doc.group({doc.add(a), doc.add(b)}, GroupOp::Keep, &kept));
    const NodeId cutter = doc.add(hole);
    EXPECT_FALSE(doc.mustKeepParts({kept, cutter}));
    ASSERT_TRUE(doc.group({kept, cutter}, GroupOp::Combine, &welded));
    EXPECT_NEAR(volume(localShape(*doc.find(welded))), 12000 - 4000, 1e-3);
}

TEST(Shaping, SmoothOutlineRoundsGentleCornersAndKeepsTheShapeInPlace)
{
    // A twelve-sided prism, standing upright and turned, like a sketched fin.
    Outline o;
    std::vector<std::array<double, 2>> corners;
    for (int i = 0; i < 12; ++i)
        corners.push_back({10 * std::cos(i * kPi / 6), 10 * std::sin(i * kPi / 6)});
    o.push_back(corners[0]);
    for (int i = 0; i < 12; ++i) {
        const auto a = corners[i], b = corners[(i + 1) % 12];
        for (double t : {1.0 / 3, 2.0 / 3, 1.0})
            o.push_back({a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t});
    }
    Node n;
    n.kind = ShapeKind::Imported;
    n.model = makeExtrudedModel({{o}}, 3, true);
    n.size = n.model->size;
    n.position = {40, 5, 20};
    n.rotation = {90, 0, 60};
    const double before = volume(worldShape(n));
    const Vec3 middle = worldBounds(n).center();

    const Node round = smoothed(n);
    EXPECT_GT(volume(worldShape(round)), before + 3);
    EXPECT_LT(volume(worldShape(round)), kPi * 100 * 3 * 1.01);
    EXPECT_LT(length(worldBounds(round).center() - middle), 0.05);
    EXPECT_EQ(round.rotation, n.rotation);
    EXPECT_THROW(smoothed(round), GeometryError); // already curved

    // A square's corners are sharp, so they stay.
    Node square = n;
    square.cache.reset();
    square.model = makeExtrudedModel(
        {{{{0, 0}, {3, 0}, {7, 0}, {10, 0}, {10, 3}, {10, 7}, {10, 10},
           {7, 10}, {3, 10}, {0, 10}, {0, 7}, {0, 3}, {0, 0}}}},
        5, true);
    square.size = square.model->size;
    EXPECT_NEAR(volume(worldShape(smoothed(square))), 500, 0.1);
    EXPECT_THROW(smoothed(makeShape("cube")), GeometryError);
}

// Regression: a thin forked window bar "crossed itself" when smoothed.
TEST(Shaping, SmoothOutlineKeepsThinForkedBarsFromCrossing)
{
    // Traced from the shape that failed, in tenths of a millimetre.
    const std::vector<std::array<double, 2>> corners{
        {313, 342}, {335, 312}, {390, 355}, {438, 408}, {469, 464}, {500, 408},
        {552, 355}, {607, 309}, {632, 342}, {579, 383}, {527, 446}, {484, 521},
        {477, 928}, {449, 928}, {455, 520}, {418, 448}, {364, 383}};
    Outline outline{{corners[0][0] / 10, corners[0][1] / 10}};
    for (std::size_t i = 0; i < corners.size(); ++i) {
        const auto a = corners[i], b = corners[(i + 1) % corners.size()];
        for (double t : {1 / 3.0, 2 / 3.0, 1.0})
            outline.push_back({(a[0] + (b[0] - a[0]) * t) / 10, (a[1] + (b[1] - a[1]) * t) / 10});
    }
    Node bar = makeShape("cube");
    bar.kind = ShapeKind::Imported;
    bar.model = makeExtrudedModel({{outline}}, 2, true);
    bar.size = bar.model->size;

    const Node round = smoothed(bar);
    const double before = volume(worldShape(bar));
    EXPECT_NEAR(volume(worldShape(round)), before, before * 0.1);
    EXPECT_NEAR(round.size.x, bar.size.x, 1);
}

// Regression: saving a scene of sculpted models as STL froze the app.
TEST(Export, DetailedSculptedModelsSaveQuickly)
{
    const auto ball = std::make_shared<Node>(shape("sphere", {0, 0, 0}, {60, 60, 60}));
    const auto figure = std::make_shared<Node>(makeClayNode(blendClay({ball}, 0, 150)));
    const std::size_t triangles = figure->model->triangles.size() / 3;
    ASSERT_GT(triangles, kMaxBooleanTriangles);

    TempDir dir;
    const auto start = std::chrono::steady_clock::now();
    exportStl({figure}, dir.path / "figure.stl", false);
    EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::seconds(5));
    EXPECT_EQ(fs::file_size(dir.path / "figure.stl"), 84 + 50 * triangles);
    const ImportResult back = importFile(dir.path / "figure.stl", {1.0, 3.0});
    EXPECT_NEAR(back.node.size.x, figure->size.x, 0.01);
    EXPECT_NEAR(back.node.size.z, figure->size.z, 0.01);

    EXPECT_THROW(exportStep({figure}, dir.path / "figure.step"), GeometryError);
}

TEST(Shaping, KnurlCutsAGripAndLeavesTheInsideAlone)
{
    Document doc;
    const NodeId body = doc.add(shape("cylinder", {30, -20, 9}, {19, 19, 18}));
    Node bore = shape("cylinder", {30, -20, 6}, {6, 6, 14});
    bore.hole = true;
    NodeId g = 0;
    ASSERT_TRUE(doc.group({body, doc.add(bore)}, GroupOp::Combine, &g));
    const Node plain = *doc.find(g);
    const double before = nodeVolume(plain);
    const double side = kPi * 19 * 18;

    for (bool diamond : {true, false}) {
        SCOPED_TRACE(diamond);
        KnurlSpec spec;
        spec.diamond = diamond;
        spec.count = 24;
        const Node grip = knurled(plain, spec);
        const double gone = before - nodeVolume(grip);
        EXPECT_GT(gone, side * 0.35 * 0.2);
        EXPECT_LT(gone, side * 0.35); // only a skin as deep as the grooves
        EXPECT_NEAR(grip.size.x, 19, 0.1);
        EXPECT_NEAR(grip.size.z, 18, 0.01);
        EXPECT_NEAR(grip.position.x, 30, 0.1);
        EXPECT_NEAR(grip.position.y, -20, 0.1);
        EXPECT_NEAR(worldBounds(grip).min.z, 0, 0.01);

        spec.smoothTop = 6;
        spec.smoothBottom = 6;
        EXPECT_LT(before - nodeVolume(knurled(plain, spec)), gone * 0.5);
    }
    EXPECT_THROW(knurled(shape("box", {0, 0, 5}, {40, 10, 10}), {}), GeometryError);
    KnurlSpec deep;
    deep.depth = 8;
    EXPECT_THROW(knurled(plain, deep), GeometryError);
}

TEST(Textures, EveryPatternCutsOrSitsOnAPlateQuickly)
{
    for (int type = 0; type < 6; ++type) {
        SCOPED_TRACE(type);
        TextureSpec spec = textureDefaults(TextureType(type));
        Node texture = makeTextureNode(spec);
        EXPECT_LE(texture.size.x, spec.width + 0.01);
        EXPECT_LE(texture.size.y, spec.depth + 0.01);
        EXPECT_NEAR(texture.size.z, spec.height, 0.1);
        EXPECT_EQ(texture.hole, type != int(TextureType::Dots));

        // On a 5 mm plate: grips half sunk, vents right through the top 3 mm.
        const bool vent = type >= int(TextureType::Slots);
        texture.position.z = 5 - (vent ? 3 : texture.size.z / 2) + texture.size.z / 2;
        Document doc;
        const NodeId plate = doc.add(shape("box", {0, 0, 2.5}, {44, 34, 5}));
        const auto start = std::chrono::steady_clock::now();
        NodeId g = 0;
        const Status s = doc.group({plate, doc.add(texture)}, GroupOp::Combine, &g);
        ASSERT_TRUE(s) << s.message;
        const double seconds =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        printf("texture %d grouped in %.1f s\n", type, seconds);
        EXPECT_LT(seconds, 60);
        const double change = nodeVolume(*doc.find(g)) - 44 * 34 * 5;
        if (texture.hole)
            EXPECT_LT(change, -50);
        else
            EXPECT_GT(change, 50);
    }
    TextureSpec bad = textureDefaults(TextureType::RoundHoles);
    bad.size = 9;
    EXPECT_THROW(makeTextureNode(bad), GeometryError);
    TextureSpec huge = textureDefaults(TextureType::RoundHoles);
    huge.width = huge.depth = 900;
    EXPECT_THROW(makeTextureNode(huge), GeometryError);
}
