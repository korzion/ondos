#include "ondos/auto_controller/plate_world.h"

#include <BulletCollision/BroadphaseCollision/btDbvtBroadphase.h>
#include <BulletCollision/BroadphaseCollision/btOverlappingPairCache.h>
#include <BulletCollision/CollisionDispatch/btCollisionDispatcher.h>
#include <BulletCollision/CollisionDispatch/btDefaultCollisionConfiguration.h>
#include <BulletCollision/CollisionShapes/btBoxShape.h>
#include <BulletCollision/CollisionShapes/btSphereShape.h>
#include <BulletCollision/NarrowPhaseCollision/btPersistentManifold.h>
#include <BulletDynamics/Featherstone/btMultiBody.h>
#include <BulletDynamics/Featherstone/btMultiBodyConstraintSolver.h>
#include <BulletDynamics/Featherstone/btMultiBodyDynamicsWorld.h>
#include <BulletDynamics/Featherstone/btMultiBodyLinkCollider.h>
#include <LinearMath/btAlignedObjectArray.h>
#include <LinearMath/btQuaternion.h>
#include <LinearMath/btVector3.h>

#include <cmath>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>

static_assert(sizeof(btScalar) == sizeof(double), "Bullet must be built with BT_USE_DOUBLE_PRECISION, as PyBullet");

namespace ondos::auto_controller {
namespace {

constexpr double kGravityMS2 = 9.81;
constexpr double kMmPerM = 1000.0;
constexpr double kGPerKg = 1000.0;
constexpr double kRadPerDeg = 3.14159265358979323846 / 180.0;  // as Python's math.radians
constexpr double kPlateThicknessMm = 5.0;  // collision body only; the ball rolls on its top face at z = 0
// Bullet multiplies the sliding friction and the restitution of the two bodies in a contact and combines their
// rolling friction; the static bodies get 1 and 0, so the ball's values are the ones that act. The plate gets
// restitution 0, so the ball does not bounce on the floor.
constexpr double kStaticFriction = 1.0;
constexpr double kStaticRollingFrictionM = 0.0;
constexpr double kWallRestitution = 1.0;
constexpr double kPlateRestitution = 0.0;
// friction_coeff is the rolling resistance: it is what slows a rolling ball. Sliding friction makes the ball roll,
// which needs only (2/7)·tan(tilt) < 0.05; along a wall it also slows the ball, with the same result for any
// realistic value (0.3 to 1 tested), so it is a fixed value.
constexpr double kBallGripFriction = 1.0;
constexpr double kNoDamping = 0.0;  // btMultiBody adds damping by default; friction is the only loss we model
// Bullet applies restitution only to contacts faster than this speed (its default is 0.2 m/s). With a max tilt of a
// few degrees most wall hits are slower, so the default would make restitution useless.
// ASSUMPTION (as in the Python PlateWorld): 0.01 m/s lets the slow wall hits bounce and still lets a ball rest
// against a wall without jitter.
constexpr double kRestitutionVelocityThresholdMS = 0.01;

// PyBullet's world (PhysicsServerCommandProcessor::createEmptyDynamicsWorld and URDF2Bullet in Bullet 3.25/3.26):
constexpr double kCollisionMarginM = 0.001;  // m_defaultCollisionMargin of the shapes
constexpr double kSolverErp2 = 0.08;
constexpr double kSolverFrictionErp = 0.2;
constexpr double kSolverLinearSlopM = 0.00001;
constexpr int kSolverIterations = 50;
constexpr double kSolverWarmstartingFactor = 0.1;
constexpr double kSolverLeastSquaresResidualThreshold = 1e-7;

double to_m(double value_mm) { return value_mm / kMmPerM; }

// PyBullet's broadphase filter: a pair is tested when either proxy's group is in the other's mask.
struct GroupOrMaskFilter : btOverlapFilterCallback {
  bool needBroadphaseCollision(btBroadphaseProxy* proxy0, btBroadphaseProxy* proxy1) const override {
    return (proxy0->m_collisionFilterGroup & proxy1->m_collisionFilterMask) != 0 ||
           (proxy1->m_collisionFilterGroup & proxy0->m_collisionFilterMask) != 0;
  }
};

// One body as PyBullet's createMultiBody makes it: a btMultiBody without links, its shape as the base collider.
struct Body {
  std::unique_ptr<btCollisionShape> shape;
  std::unique_ptr<btMultiBody> multi_body;
  std::unique_ptr<btMultiBodyLinkCollider> collider;
};

// A global of Bullet, which PyBullet sets for every world. Here it is set once, because the training makes worlds in
// several threads at the same time.
void set_global_margin() {
  static const bool kIsSet = [] {
    gDbvtMargin = btScalar(0);
    return true;
  }();
  static_cast<void>(kIsSet);
}

// The whole Bullet world of one episode; PyBullet also makes a new world at resetSimulation.
struct World {
  World() {
    set_global_margin();
    configuration = std::make_unique<btDefaultCollisionConfiguration>();
    dispatcher = std::make_unique<btCollisionDispatcher>(configuration.get());
    pair_cache = std::make_unique<btHashedOverlappingPairCache>();
    pair_cache->setOverlapFilterCallback(&filter);
    broadphase = std::make_unique<btDbvtBroadphase>(pair_cache.get());
    broadphase->setVelocityPrediction(0);
    solver = std::make_unique<btMultiBodyConstraintSolver>();
    world = std::make_unique<btMultiBodyDynamicsWorld>(dispatcher.get(), broadphase.get(), solver.get(),
                                                       configuration.get());
    world->setForceUpdateAllAabbs(false);
    world->setGravity(btVector3(0, 0, 0));
    btContactSolverInfo& info = world->getSolverInfo();
    info.m_erp2 = kSolverErp2;
    info.m_frictionERP = kSolverFrictionErp;
    info.m_linearSlop = kSolverLinearSlopM;
    info.m_numIterations = kSolverIterations;
    info.m_minimumSolverBatchSize = 0;
    info.m_warmstartingFactor = kSolverWarmstartingFactor;
    info.m_leastSquaresResidualThreshold = kSolverLeastSquaresResidualThreshold;
    info.m_restitutionVelocityThreshold = kRestitutionVelocityThresholdMS;
  }

  ~World() {
    // The bodies leave the world before they are deleted, the world before the parts it uses.
    for (auto body = bodies.rbegin(); body != bodies.rend(); ++body) {
      world->removeMultiBody(body->multi_body.get());
      world->removeCollisionObject(body->collider.get());
    }
    bodies.clear();
    world.reset();
  }

  World(const World&) = delete;
  World& operator=(const World&) = delete;

  // A body at centre_m; mass 0 makes it static, as in PyBullet.
  const Body& add_body(std::unique_ptr<btCollisionShape> shape, double mass_kg, const btVector3& centre_m) {
    shape->setMargin(kCollisionMarginM);
    btVector3 inertia(0, 0, 0);
    if (mass_kg != 0.0) {
      shape->calculateLocalInertia(mass_kg, inertia);
    }
    const bool is_static = mass_kg == 0.0;
    Body body;
    body.shape = std::move(shape);
    body.multi_body = std::make_unique<btMultiBody>(0, mass_kg, inertia, is_static, false);
    btTransform transform;
    transform.setIdentity();
    transform.setOrigin(centre_m);
    body.multi_body->setBaseWorldTransform(transform);
    body.collider = std::make_unique<btMultiBodyLinkCollider>(body.multi_body.get(), -1);
    body.collider->setCollisionShape(body.shape.get());
    body.collider->setWorldTransform(transform);
    const int group = is_static ? int(btBroadphaseProxy::StaticFilter) : int(btBroadphaseProxy::DefaultFilter);
    const int mask = is_static ? int(btBroadphaseProxy::AllFilter ^ btBroadphaseProxy::StaticFilter)
                               : int(btBroadphaseProxy::AllFilter);
    world->addCollisionObject(body.collider.get(), group, mask);
    if (is_static) {
      body.collider->setCollisionFlags(body.collider->getCollisionFlags() | btCollisionObject::CF_STATIC_OBJECT);
    }
    body.multi_body->setBaseCollider(body.collider.get());
    body.multi_body->setHasSelfCollision(false);
    body.multi_body->finalizeMultiDof();
    body.multi_body->setBaseWorldTransform(transform);
    update_transforms(*body.multi_body);
    world->addMultiBody(body.multi_body.get());
    bodies.push_back(std::move(body));
    return bodies.back();
  }

  static void update_transforms(btMultiBody& multi_body) {
    btAlignedObjectArray<btQuaternion> scratch_q;
    btAlignedObjectArray<btVector3> scratch_m;
    multi_body.forwardKinematics(scratch_q, scratch_m);
    scratch_q.resize(multi_body.getNumLinks() + 1);
    scratch_m.resize(multi_body.getNumLinks() + 1);
    multi_body.updateCollisionObjectWorldTransforms(scratch_q, scratch_m);
  }

  GroupOrMaskFilter filter;
  std::unique_ptr<btDefaultCollisionConfiguration> configuration;
  std::unique_ptr<btCollisionDispatcher> dispatcher;
  std::unique_ptr<btHashedOverlappingPairCache> pair_cache;
  std::unique_ptr<btDbvtBroadphase> broadphase;
  std::unique_ptr<btMultiBodyConstraintSolver> solver;
  std::unique_ptr<btMultiBodyDynamicsWorld> world;
  std::vector<Body> bodies;
};

void set_contact(const Body& body, double friction, double rolling_friction_m, double restitution) {
  body.collider->setFriction(friction);
  body.collider->setRollingFriction(rolling_friction_m);
  body.collider->setRestitution(restitution);
}

std::array<double, 3> times_transposed(const std::array<std::array<double, 3>, 3>& matrix,
                                       const std::array<double, 3>& vector) {
  std::array<double, 3> result{};
  for (std::size_t row = 0; row < 3; ++row) {
    for (std::size_t col = 0; col < 3; ++col) {
      result[row] += matrix[col][row] * vector[col];
    }
  }
  return result;
}

std::array<std::array<double, 3>, 3> times(const std::array<std::array<double, 3>, 3>& a,
                                           const std::array<std::array<double, 3>, 3>& b) {
  std::array<std::array<double, 3>, 3> result{};
  for (std::size_t row = 0; row < 3; ++row) {
    for (std::size_t col = 0; col < 3; ++col) {
      for (std::size_t k = 0; k < 3; ++k) {
        result[row][col] += a[row][k] * b[k][col];
      }
    }
  }
  return result;
}

}  // namespace

std::array<double, 3> gravity_in_plate_frame_m_s2(double tilt_x_deg, double tilt_y_deg) {
  const double angle_y_rad = tilt_x_deg * kRadPerDeg;
  const double angle_x_rad = -(tilt_y_deg * kRadPerDeg);
  const double cy = std::cos(angle_y_rad);
  const double sy = std::sin(angle_y_rad);
  const double cx = std::cos(angle_x_rad);
  const double sx = std::sin(angle_x_rad);
  const std::array<std::array<double, 3>, 3> turn_about_y = {{{cy, 0.0, sy}, {0.0, 1.0, 0.0}, {-sy, 0.0, cy}}};
  const std::array<std::array<double, 3>, 3> turn_about_x = {{{1.0, 0.0, 0.0}, {0.0, cx, -sx}, {0.0, sx, cx}}};
  return times_transposed(times(turn_about_y, turn_about_x), {0.0, 0.0, -kGravityMS2});
}

struct PlateWorld::Bullet {
  std::unique_ptr<World> world;
  std::vector<WallSegment> walls;
  std::map<const btCollisionObject*, std::size_t> wall_of_collider;  // collider -> index in walls
  std::optional<std::size_t> ball_index;  // the ball's place in world->bodies (an index, not a pointer into it)
  double ball_radius_mm = 0.0;
  std::set<std::size_t> touching_walls;

  [[nodiscard]] const Body& checked_ball() const {
    if (!ball_index) {
      throw std::logic_error("PlateWorld: call build() first");
    }
    return world->bodies[*ball_index];
  }

  void add_plate(double width_mm, double height_mm) {
    const btVector3 half_extents_m(to_m(width_mm / 2.0), to_m(height_mm / 2.0), to_m(kPlateThicknessMm / 2.0));
    const Body& plate = world->add_body(std::make_unique<btBoxShape>(half_extents_m), 0.0,
                                        btVector3(0.0, 0.0, to_m(-kPlateThicknessMm / 2.0)));
    set_contact(plate, kStaticFriction, kStaticRollingFrictionM, kPlateRestitution);
  }

  void add_wall(const WallSegment& wall, const MazeGrid& maze) {
    // A wall is one cell long plus its thickness, so walls meeting at a corner close it.
    const double length_mm = maze.cell_size_mm() + maze.wall_thickness_mm();
    const double along_x_mm = wall.is_along_x ? length_mm : maze.wall_thickness_mm();
    const double along_y_mm = wall.is_along_x ? maze.wall_thickness_mm() : length_mm;
    const btVector3 half_extents_m(to_m(along_x_mm / 2.0), to_m(along_y_mm / 2.0), to_m(maze.wall_height_mm() / 2.0));
    const Body& body =
        world->add_body(std::make_unique<btBoxShape>(half_extents_m), 0.0,
                        btVector3(to_m(wall.centre_x_mm), to_m(wall.centre_y_mm), to_m(maze.wall_height_mm() / 2.0)));
    set_contact(body, kStaticFriction, kStaticRollingFrictionM, kWallRestitution);
    wall_of_collider[body.collider.get()] = walls.size();
    walls.push_back(wall);
  }

  void add_ball(double radius_mm, double mass_g, const EpisodeParams& params) {
    const Body& body = world->add_body(std::make_unique<btSphereShape>(to_m(radius_mm)), mass_g / kGPerKg,
                                       btVector3(0.0, 0.0, to_m(radius_mm)));
    // Bullet's rolling friction is a lever arm in metres: rolling resistance × radius.
    set_contact(body, kBallGripFriction, params.friction_coeff * radius_mm / kMmPerM, params.restitution);
    body.multi_body->setLinearDamping(kNoDamping);
    body.multi_body->setAngularDamping(kNoDamping);
    ball_index = world->bodies.size() - 1;
  }

  // Walls that have a contact manifold with points with the ball, as PyBullet's getContactPoints reports them.
  [[nodiscard]] std::set<std::size_t> touching_walls_now() const {
    std::set<std::size_t> touching;
    btCollisionDispatcher& dispatcher = *world->dispatcher;
    for (int i = 0; i < dispatcher.getNumManifolds(); ++i) {
      const btPersistentManifold* manifold = dispatcher.getManifoldByIndexInternal(i);
      if (manifold->getNumContacts() == 0) {
        continue;
      }
      const btCollisionObject* other = nullptr;
      const btCollisionObject* ball_collider = checked_ball().collider.get();
      if (manifold->getBody0() == ball_collider) {
        other = manifold->getBody1();
      } else if (manifold->getBody1() == ball_collider) {
        other = manifold->getBody0();
      }
      const auto wall = wall_of_collider.find(other);
      if (wall != wall_of_collider.end()) {
        touching.insert(wall->second);
      }
    }
    return touching;
  }
};

PlateWorld::PlateWorld() : bullet_(std::make_unique<Bullet>()) {}
PlateWorld::~PlateWorld() = default;
PlateWorld::PlateWorld(PlateWorld&&) noexcept = default;
PlateWorld& PlateWorld::operator=(PlateWorld&&) noexcept = default;

void PlateWorld::build(const MazeGrid& maze, const TrainEnvConfig& config, const EpisodeParams& params) {
  Bullet& bullet = *bullet_;
  bullet.ball_index.reset();
  bullet.walls.clear();
  bullet.wall_of_collider.clear();
  bullet.world.reset();
  bullet.world = std::make_unique<World>();
  set_tilt(0.0, 0.0);
  // The bodies in PyBullet's order (plate, walls, ball): the solver goes through the contacts in this order.
  bullet.add_plate(config.plate_width_mm, config.plate_height_mm);
  for (const WallSegment& wall : wall_segments(maze)) {
    bullet.add_wall(wall, maze);
  }
  bullet.ball_radius_mm = maze.ball_diameter_mm() / 2.0;
  bullet.add_ball(bullet.ball_radius_mm, config.ball_mass_g, params);
  bullet.touching_walls.clear();
}

void PlateWorld::place_ball(double x_mm, double y_mm) {
  // As PyBullet's resetBasePositionAndOrientation and resetBaseVelocity: at rest, not turned.
  btMultiBody& ball = *bullet_->checked_ball().multi_body;
  ball.setBaseVel(btVector3(0, 0, 0));
  ball.setBasePos(btVector3(to_m(x_mm), to_m(y_mm), to_m(bullet_->ball_radius_mm)));
  ball.setBaseOmega(btVector3(0, 0, 0));
  ball.setWorldToBaseRot(btQuaternion(0, 0, 0, 1).inverse());
  World::update_transforms(ball);
  bullet_->world->world->updateSingleAabb(ball.getBaseCollider());
}

void PlateWorld::set_tilt(double tilt_x_deg, double tilt_y_deg) {
  if (!bullet_->world) {
    return;  // build() starts every world level
  }
  const std::array<double, 3> gravity = gravity_in_plate_frame_m_s2(tilt_x_deg, tilt_y_deg);
  bullet_->world->world->setGravity(btVector3(gravity[0], gravity[1], gravity[2]));
}

std::vector<WallContact> PlateWorld::step() {
  Bullet& bullet = *bullet_;
  const std::array<double, 2> velocity_before_mm_s = ball_velocity_mm_s();
  bullet.world->world->stepSimulation(1.0 / kPhysicsHz, 0);  // one step of the given length, as PyBullet
  const std::set<std::size_t> touching_now = bullet.touching_walls_now();
  std::vector<WallContact> new_contacts;
  for (const std::size_t wall : touching_now) {
    if (bullet.touching_walls.count(wall) == 0) {
      new_contacts.push_back({bullet.walls[wall], velocity_before_mm_s});
    }
  }
  bullet.touching_walls = touching_now;
  return new_contacts;
}

const std::vector<WallSegment>& PlateWorld::walls() const { return bullet_->walls; }

std::array<double, 2> PlateWorld::ball_position_mm() const {
  const btVector3& position_m = bullet_->checked_ball().multi_body->getBasePos();
  return {position_m.x() * kMmPerM, position_m.y() * kMmPerM};
}

std::array<double, 2> PlateWorld::ball_velocity_mm_s() const {
  const btVector3 velocity_m_s = bullet_->checked_ball().multi_body->getBaseVel();
  return {velocity_m_s.x() * kMmPerM, velocity_m_s.y() * kMmPerM};
}

}  // namespace ondos::auto_controller
