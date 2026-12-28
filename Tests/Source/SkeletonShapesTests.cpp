#include <doctest/doctest.h>

#include "AnimationTestUtils.h"
#include "TestUtils.h"

#include <Suevite/Animation/AnimationPose.h>
#include <Suevite/Animation/InverseKinematics.h>
#include <Suevite/Animation/Retargeting.h>
#include <Suevite/Animation/SkeletonShapes.h>
#include <Suevite/Scene/Components.h>

#include <glm/gtc/constants.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

using namespace Suevite;
using namespace AnimationTest;

namespace {
	struct Posed
	{
		explicit Posed(const char* model)
			: Source(LoadModel(std::filesystem::path(SUEVITE_TEST_DATA_DIR) / "Animation" / model))
		{
			REQUIRE(Source);
			Pose = SampleAnimation(*Source, nullptr, 0);
			Compose();
		}
		void Compose() { REQUIRE(ComposeAnimationPose(*Source, Pose, Globals)); }
		uint32_t Node(const char* name) const
		{
			const int32_t node = FindNode(*Source, name);
			REQUIRE(node >= 0);
			return static_cast<uint32_t>(node);
		}
		glm::vec3 At(const char* name) const { return glm::vec3(Globals[Node(name)][3]); }
		Ref<MeshSource> Source;
		AnimationLocalPose Pose;
		std::vector<glm::mat4> Globals;
	};
	IKChain Arm()
	{
		IKChain chain;
		chain.Joint = "LeftHand";
		chain.Type = IKChainType::TwoBone;
		return chain;
	}
	float AngleBetween(const glm::vec3& a, const glm::vec3& b)
	{
		return std::acos(std::clamp(glm::dot(glm::normalize(a), glm::normalize(b)), -1.0f, 1.0f));
	}
}

TEST_SUITE("SkeletonShapes")
{
	TEST_CASE("Limit shapes put each bone in its cone and say when it leaves")
	{
		Posed biped("Biped.gltf");
		IKChain chain = Arm();
		CHECK(SkeletonShapes::IKLimits(*biped.Source, chain, biped.Globals).empty());
		chain.JointLimits = { { .Joint = "LeftForeArm", .SwingAngle = 30, .TwistMin = -10, .TwistMax = 40 } };
		auto shapes = SkeletonShapes::IKLimits(*biped.Source, chain, biped.Globals);
		REQUIRE(shapes.size() == 1);
		const uint32_t forearm = biped.Node("LeftForeArm");
		CHECK(shapes[0].Node == forearm);
		CHECK(glm::distance(shapes[0].Origin, biped.At("LeftForeArm")) < 1e-5f);
		// At rest the bone is the cone's middle, and every point of the rim is the limit away from it.
		CHECK(glm::distance(shapes[0].BoneEnd, biped.At("LeftHand")) < 1e-4f);
		REQUIRE(shapes[0].Cone.size() > 8);
		CHECK(glm::distance(shapes[0].Cone.front(), shapes[0].Cone.back()) < 1e-5f);
		for (const glm::vec3& rim : shapes[0].Cone)
			CHECK(AngleBetween(rim - shapes[0].Origin, shapes[0].BoneEnd - shapes[0].Origin) == doctest::Approx(glm::radians(30.0f)).epsilon(0.001));
		CHECK(shapes[0].SwingInside);
		CHECK(shapes[0].TwistInside);
		// The arc spans the 50 degrees, across the bone.
		REQUIRE(shapes[0].Twist.size() > 4);
		CHECK(AngleBetween(shapes[0].Twist.front() - shapes[0].TwistCenter, shapes[0].Twist.back() - shapes[0].TwistCenter) == doctest::Approx(glm::radians(50.0f)).epsilon(0.001));
		CHECK(AngleBetween(shapes[0].Twist.front() - shapes[0].TwistCenter, shapes[0].TwistNow - shapes[0].TwistCenter) == doctest::Approx(glm::radians(10.0f)).epsilon(0.001));
		CHECK(std::abs(glm::dot(shapes[0].Twist.front() - shapes[0].TwistCenter, shapes[0].BoneEnd - shapes[0].Origin)) < 1e-5f);

		const auto cone = shapes[0].Cone;
		const glm::vec3 axis = RestBoneAxis(*biped.Source, forearm, biped.Node("LeftHand"));
		const glm::vec3 side = glm::normalize(glm::cross(axis, std::abs(axis.y) < 0.9f ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0)));
		const glm::quat rest = biped.Pose.Nodes[forearm].Rotation;
		SUBCASE("Swung out")
		{
			biped.Pose.Nodes[forearm].Rotation = rest * glm::angleAxis(glm::radians(45.0f), side);
			biped.Compose();
			shapes = SkeletonShapes::IKLimits(*biped.Source, chain, biped.Globals);
			REQUIRE(shapes.size() == 1);
			CHECK_FALSE(shapes[0].SwingInside);
			CHECK(shapes[0].TwistInside);
			CHECK(glm::distance(shapes[0].BoneEnd, biped.At("LeftHand")) < 1e-4f);
			// The cone stays where the rest pose has it.
			for (size_t i = 0; i < cone.size(); i++)
				CHECK(glm::distance(cone[i], shapes[0].Cone[i]) < 1e-4f);
		}
		SUBCASE("Twisted out")
		{
			for (const auto& [twist, inside] : { std::pair(-25.0f, false), std::pair(-5.0f, true), std::pair(35.0f, true), std::pair(55.0f, false) })
			{
				CAPTURE(twist);
				biped.Pose.Nodes[forearm].Rotation = rest * glm::angleAxis(glm::radians(twist), axis);
				biped.Compose();
				shapes = SkeletonShapes::IKLimits(*biped.Source, chain, biped.Globals);
				REQUIRE(shapes.size() == 1);
				CHECK(shapes[0].SwingInside);
				CHECK(shapes[0].TwistInside == inside);
			}
		}
		SUBCASE("Turned along with its parents")
		{
			const uint32_t upper = biped.Node("LeftUpperArm");
			biped.Pose.Nodes[upper].Rotation = biped.Pose.Nodes[upper].Rotation * glm::angleAxis(1.0f, glm::normalize(glm::vec3(1, 2, 3)));
			biped.Compose();
			shapes = SkeletonShapes::IKLimits(*biped.Source, chain, biped.Globals);
			REQUIRE(shapes.size() == 1);
			CHECK(shapes[0].SwingInside);
			CHECK(shapes[0].TwistInside);
			CHECK(glm::distance(shapes[0].BoneEnd, biped.At("LeftHand")) < 1e-4f);
			CHECK(glm::distance(shapes[0].Cone.front(), cone.front()) > 0.05f);
		}
	}

	TEST_CASE("Limit shapes leave out what does not apply")
	{
		Posed biped("Biped.gltf");
		IKChain chain = Arm();
		chain.SwingAngle = 20;
		// The chain's own limits are for the joints it turns, not the hand; only a cone, so no arc.
		auto shapes = SkeletonShapes::IKLimits(*biped.Source, chain, biped.Globals);
		REQUIRE(shapes.size() == 2);
		CHECK(shapes[0].Twist.empty());
		chain.JointLimits = { { .Joint = "LeftHand", .TwistMin = -5, .TwistMax = 5 } };
		shapes = SkeletonShapes::IKLimits(*biped.Source, chain, biped.Globals);
		REQUIRE(shapes.size() == 3);
		CHECK(shapes[2].Node == biped.Node("LeftHand"));
		CHECK(shapes[2].Cone.empty());
		CHECK_FALSE(shapes[2].Twist.empty());

		CHECK(SkeletonShapes::IKLimits(*biped.Source, chain, std::span(biped.Globals).first(2)).empty());
		auto broken = biped.Globals;
		broken[biped.Node("LeftForeArm")][3].x = std::numeric_limits<float>::quiet_NaN();
		for (const JointLimitShape& shape : SkeletonShapes::IKLimits(*biped.Source, chain, broken))
			CHECK(shape.Node == biped.Node("LeftHand"));
		chain.Joint = "Gone";
		CHECK(SkeletonShapes::IKLimits(*biped.Source, chain, biped.Globals).empty());
		chain = Arm();
		chain.Type = IKChainType::LookAt;
		chain.SwingAngle = 20;
		CHECK(SkeletonShapes::IKLimits(*biped.Source, chain, biped.Globals).empty());
	}

	TEST_CASE("Turned positions follow a joint map's offsets and keep the bones' lengths")
	{
		const Posed source("MixamoRig.gltf"), target("UnrealRig.gltf");
		const auto rest = SkeletonShapes::RestPositions(*source.Source);
		REQUIRE(rest.size() == source.Source->Nodes.size());
		std::vector<std::string> warnings;
		auto map = Retargeting::BuildMap(*target.Source, *source.Source, {}, warnings);
		auto turned = SkeletonShapes::TurnedPositions(*source.Source, map.SourceRest.Rotations);
		REQUIRE(turned.size() == rest.size());
		for (size_t i = 0; i < rest.size(); i++)
			CHECK(glm::distance(turned[i], rest[i]) < 1e-4f);

		AnimationRetargetJoint pair;
		pair.Source = "mixamorig:LeftArm";
		pair.Target = "upperarm_l";
		pair.Offset = { 0, 0, 40 };
		map = Retargeting::BuildMap(*target.Source, *source.Source, { pair }, warnings);
		turned = SkeletonShapes::TurnedPositions(*source.Source, map.SourceRest.Rotations);
		REQUIRE(turned.size() == rest.size());
		const uint32_t arm = source.Node("mixamorig:LeftArm");
		size_t moved = 0;
		for (uint32_t i = 0; i < rest.size(); i++)
		{
			const bool below = IsAncestor(*source.Source, arm, i);
			if (!below)
				CHECK(glm::distance(turned[i], rest[i]) < 1e-4f);
			else if (glm::distance(turned[i], rest[i]) > 0.01f)
				moved++;
			if (const int32_t parent = source.Source->Nodes[i].Parent; parent >= 0)
				CHECK(glm::distance(turned[i], turned[parent]) == doctest::Approx(glm::distance(rest[i], rest[parent])).epsilon(0.001));
		}
		CHECK(moved > 0);
		CHECK(SkeletonShapes::TurnedPositions(*source.Source, std::span(map.SourceRest.Rotations).first(1)).empty());
	}

	TEST_CASE("The preview frames the skeleton, turns it and picks the joint in front")
	{
		const Posed biped("Biped.gltf");
		const auto shown = SkeletonShapes::ShownNodes(*biped.Source);
		REQUIRE_FALSE(shown.empty());
		const auto rest = SkeletonShapes::RestPositions(*biped.Source);
		const glm::vec2 size(300, 200);
		SkeletonCamera camera{ .Yaw = 0, .Pitch = 0 };
		const auto points = SkeletonShapes::Project(rest, rest, shown, camera, size);
		REQUIRE(points.size() == rest.size());
		for (const uint32_t node : shown)
		{
			CHECK(points[node].x >= 0);
			CHECK(points[node].x <= size.x);
			CHECK(points[node].y >= 0);
			CHECK(points[node].y <= size.y);
		}
		// Up is up, and the model's left (+X) is on the viewer's right, as it faces them.
		CHECK(points[biped.Node("Head")].y < points[biped.Node("Hips")].y);
		CHECK((points[biped.Node("LeftHand")].x > points[biped.Node("Hips")].x) == (rest[biped.Node("LeftHand")].x > rest[biped.Node("Hips")].x));
		const uint32_t hand = biped.Node("LeftHand");
		CHECK(SkeletonShapes::Pick(points, shown, glm::vec2(points[hand]) + glm::vec2(2, 1), 8) == static_cast<int32_t>(hand));
		CHECK(SkeletonShapes::Pick(points, shown, { -100, -100 }, 8) == -1);

		// Joints on top of each other: the nearer one.
		const std::vector<glm::vec3> stacked = { { 10, 10, -1 }, { 10.2f, 10, 3 }, { 10, 10, 1 } };
		const std::vector<uint32_t> all = { 0, 1, 2 };
		CHECK(SkeletonShapes::Pick(stacked, all, { 10, 10 }, 5) == 1);

		// Half a turn swaps left and right, and zooming spreads the joints.
		camera.Yaw = glm::pi<float>();
		const auto behind = SkeletonShapes::Project(rest, rest, shown, camera, size);
		CHECK(behind[hand].x - 150 == doctest::Approx(150 - points[hand].x).epsilon(0.01));
		camera.Yaw = 0;
		camera.Move(4);
		const auto close = SkeletonShapes::Project(rest, rest, shown, camera, size);
		CHECK(std::abs(close[hand].x - 150) > std::abs(points[hand].x - 150) * 1.5f);
		camera.Move(1000);
		CHECK(camera.Zoom == SkeletonCamera::MaxZoom);
		camera.Orbit({ 0, 1e6f });
		CHECK(camera.Pitch == SkeletonCamera::MaxPitch);

		// Parents are the nearest that show.
		for (const uint32_t node : shown)
			if (const int32_t parent = SkeletonShapes::ShownParent(*biped.Source, shown, node); parent >= 0)
				CHECK(IsAncestor(*biped.Source, static_cast<uint32_t>(parent), node));
		CHECK(SkeletonShapes::ShownParent(*biped.Source, shown, biped.Node("LeftHand")) == static_cast<int32_t>(biped.Node("LeftForeArm")));
	}
}
