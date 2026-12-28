#include "Panels/AnimationJointMapPanel.h"

#include "EditorColors.h"

#include "Suevite/Animation/AnimationPose.h"
#include "Suevite/Asset/MeshSource.h"
#include "Suevite/Automation/AutomationSession.h"

#include <imgui.h>
#include <misc/cpp/imgui_stdlib.h>
#include <spdlog/fmt/ranges.h>

#include <algorithm>
#include <cmath>

namespace Suevite {

	void AnimationJointMapPanel::OnOpened()
	{
		const auto& scene = m_Context.Session.GetScene();
		const auto models = scene ? JointAssetEdit::FindJointMapModels(*scene, m_Draft.GetPath(), m_Context.Session.GetSelection()) : JointAssetEdit::JointMapModels{};
		m_Source.Set(models.Source);
		m_Target.Set(models.Target);
	}

	const AnimationJointMapPanel::Report* AnimationJointMapPanel::GetReport() const
	{
		const Ref<MeshSource>& source = m_Source.GetSource();
		const Ref<MeshSource>& target = m_Target.GetSource();
		if (!source || !target)
		{
			m_Report.reset();
			return nullptr;
		}
		const auto& pairs = m_Draft.GetAsset().Joints;
		if (m_Report && source == m_Report->Source.lock() && target == m_Report->Target.lock() && pairs == m_Report->Pairs && m_Clip == m_Report->ClipName)
			return &*m_Report;
		Report report{ .Pairs = pairs, .Source = source, .Target = target };
		report.Map = Retargeting::BuildMap(*target, *source, pairs, report.Warnings);
		report.UnmatchedBones = Retargeting::UnmatchedHumanoidBones(*target, report.Map);
		report.ClipName = m_Clip;
		if (!m_Clip.empty())
		{
			// What baking has to say besides its error is about morph targets, which a skeleton does not show.
			std::vector<std::string> ignored;
			AnimationClip baked;
			if (const auto clip = std::ranges::find(source->Animations, m_Clip, &AnimationClip::Name); clip == source->Animations.end())
				report.ClipError = "The source has no clip '" + m_Clip + "'";
			else if (Retargeting::CheckBakeBudget(*target, *source, report.Map, *clip, report.ClipError) && Retargeting::BakeClip(*target, *source, report.Map, *clip, baked, ignored, report.ClipError))
				report.Baked = std::move(baked);
		}
		m_Report = std::move(report);
		return &*m_Report;
	}

	bool AnimationJointMapPanel::SetClip(const std::string& clip)
	{
		const Ref<MeshSource>& source = m_Source.GetSource();
		if (!clip.empty() && (!source || std::ranges::find(source->Animations, clip, &AnimationClip::Name) == source->Animations.end()))
			return false;
		m_Clip = clip;
		return true;
	}

	std::optional<JointAssetEdit::MatchedPairs> AnimationJointMapPanel::ListMatches()
	{
		const Report* report = IsOpen() ? GetReport() : nullptr;
		if (!report)
			return std::nullopt;
		const auto matched = JointAssetEdit::AddMatchedPairs(m_Draft.GetAsset(), report->Map, *m_Target.GetSource(), *m_Source.GetSource());
		m_Draft.Record();
		return matched;
	}

	nlohmann::json AnimationJointMapPanel::DescribeBody() const
	{
		nlohmann::json state = { { "source", m_Source.GetPath() }, { "target", m_Target.GetPath() }, { "sourceError", m_Source.GetError() }, { "targetError", m_Target.GetError() } };
		if (const Report* report = GetReport())
			state.update({ { "mapped", report->Map.MappedCount() }, { "unmatchedHumanoidBones", report->UnmatchedBones }, { "warnings", report->Warnings }, { "clip", m_Clip }, { "clipError", report->ClipError } });
		return state;
	}

	void AnimationJointMapPanel::DrawBody()
	{
		m_Source.Draw("Library Model (Source)");
		m_Target.Draw("Animator Model (Target)");
		ImGui::BeginDisabled(!m_Source.GetSource() || !m_Target.GetSource());
		if (ImGui::Button("List Automatic Matches"))
			if (const auto matched = ListMatches())
			{
				std::string status = fmt::format("Listed {} automatic matches", matched->Added);
				if (matched->Skipped() > 0)
					status += fmt::format("; skipped {} (a joint another pair names: {}, over the limit: {}, a name two nodes share: {})", matched->Skipped(), matched->PairedElsewhere, matched->OverLimit, matched->SharedNames);
				m_Context.SetStatus(status, false);
			}
		ImGui::EndDisabled();
		if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
			ImGui::SetTooltip("Adds a pair for every joint the name and humanoid matching finds, so the map says them outright");
		DrawSkeletons();
		DrawPairs();
		DrawReport();
	}

	void AnimationJointMapPanel::DrawSkeletons()
	{
		const Report* report = GetReport();
		if (!report)
			return;
		const Ref<MeshSource>& source = m_Source.GetSource();
		const Ref<MeshSource>& target = m_Target.GetSource();
		ImGui::SetNextItemWidth(220.0f);
		if (ImGui::BeginCombo("Preview Clip", m_Clip.empty() ? "(rest poses)" : m_Clip.c_str()))
		{
			if (ImGui::Selectable("(rest poses)", m_Clip.empty()))
				m_Clip.clear();
			for (const AnimationClip& clip : source->Animations)
				if (!clip.Name.empty() && ImGui::Selectable(clip.Name.c_str(), clip.Name == m_Clip))
					m_Clip = clip.Name;
			ImGui::EndCombo();
		}
		// The combo may have changed the clip.
		report = GetReport();
		if (!report->ClipError.empty())
			ImGui::TextColored(EditorColors::Warning(), "%s", report->ClipError.c_str());

		std::vector<glm::vec3> sourceAt, targetAt = m_TargetSkeleton.GetRest(target);
		const auto play = [](const MeshSource& model, const AnimationClip& clip, std::vector<glm::vec3>& positions) {
			std::vector<glm::mat4> globals;
			const float time = clip.Duration > 0 ? static_cast<float>(std::fmod(ImGui::GetTime(), static_cast<double>(clip.Duration))) : 0.0f;
			if (!EvaluateAnimation(model, &clip, time, globals))
				return;
			positions.clear();
			for (const glm::mat4& node : globals)
				positions.emplace_back(node[3]);
		};
		if (report->Baked)
		{
			if (const auto clip = std::ranges::find(source->Animations, m_Clip, &AnimationClip::Name); clip != source->Animations.end())
				play(*source, *clip, sourceAt);
			play(*target, *report->Baked, targetAt);
		}
		else
			sourceAt = SkeletonShapes::TurnedPositions(*source, report->Map.SourceRest.Rotations);

		const EditorColors::Palette& colors = EditorColors::Current();
		std::vector<bool> drives(source->Nodes.size());
		for (const int32_t node : report->Map.SourceOf)
			if (node >= 0)
				drives[static_cast<size_t>(node)] = true;
		// A reload can have taken the marked nodes away.
		if (m_SelectedSource >= static_cast<int32_t>(source->Nodes.size()) || m_SelectedTarget >= static_cast<int32_t>(target->Nodes.size()))
			m_SelectedSource = m_SelectedTarget = -1;
		const ImVec2 size((ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f, ImGui::GetContentRegionAvail().y * 0.4f);
		const int32_t clickedSource = m_SourceSkeleton.Draw("##SourceSkeleton", source, sourceAt, m_SelectedSource, size, [&](uint32_t node) { return drives[node] ? colors.Success : colors.Muted; });
		ImGui::SameLine();
		const int32_t clickedTarget = m_TargetSkeleton.Draw("##TargetSkeleton", target, targetAt, m_SelectedTarget, size, [&](uint32_t node) {
			if (report->Map.SourceOf[node] >= 0)
				return colors.Success;
			return std::ranges::find(report->UnmatchedBones, target->Nodes[node].Name) != report->UnmatchedBones.end() ? colors.Warning : colors.Muted;
		});
		// A joint and the one it is paired with are marked together.
		if (clickedSource >= 0)
		{
			m_SelectedSource = clickedSource;
			const auto driven = std::ranges::find(report->Map.SourceOf, clickedSource);
			m_SelectedTarget = driven != report->Map.SourceOf.end() ? static_cast<int32_t>(driven - report->Map.SourceOf.begin()) : -1;
		}
		else if (clickedTarget >= 0)
		{
			m_SelectedTarget = clickedTarget;
			m_SelectedSource = report->Map.SourceOf[static_cast<size_t>(clickedTarget)];
		}
		const auto name = [](const MeshSource& model, int32_t node) { return node >= 0 ? model.Nodes[static_cast<size_t>(node)].Name.c_str() : "(no match)"; };
		if (m_SelectedSource >= 0 || m_SelectedTarget >= 0)
			ImGui::Text("%s drives %s", name(*source, m_SelectedSource), name(*target, m_SelectedTarget));
		else
			ImGui::TextDisabled("Drag to turn, wheel to zoom, click a joint to see what it is matched with.");
	}

	void AnimationJointMapPanel::DrawJointField(const char* id, std::string& joint, const MeshSource* model)
	{
		ImGui::SetNextItemWidth(-1.0f);
		if (!model)
		{
			ImGui::InputText(id, &joint);
			RecordFinishedEdit();
			return;
		}
		if (ImGui::BeginCombo(id, joint.empty() ? "(none)" : joint.c_str(), ImGuiComboFlags_HeightLarge))
		{
			for (const MeshNode& node : model->Nodes)
				if (!node.Name.empty() && ImGui::Selectable(node.Name.c_str(), node.Name == joint))
				{
					joint = node.Name;
					m_Draft.Record();
				}
			ImGui::EndCombo();
		}
	}

	void AnimationJointMapPanel::DrawPairs()
	{
		auto& pairs = m_Draft.GetAsset().Joints;
		std::optional<size_t> removed;
		if (ImGui::BeginTable("Pairs", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV, ImVec2(0, ImGui::GetContentRegionAvail().y * 0.6f)))
		{
			ImGui::TableSetupScrollFreeze(0, 1);
			ImGui::TableSetupColumn("Source");
			ImGui::TableSetupColumn("Target");
			ImGui::TableSetupColumn("Rest Offset", ImGuiTableColumnFlags_WidthFixed, 170.0f);
			ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 22.0f);
			ImGui::TableHeadersRow();
			for (size_t i = 0; i < pairs.size(); i++)
			{
				ImGui::PushID(static_cast<int>(i));
				ImGui::TableNextRow();
				ImGui::TableSetColumnIndex(0);
				DrawJointField("##Source", pairs[i].Source, m_Source.GetSource().get());
				ImGui::TableSetColumnIndex(1);
				DrawJointField("##Target", pairs[i].Target, m_Target.GetSource().get());
				ImGui::TableSetColumnIndex(2);
				ImGui::SetNextItemWidth(-1.0f);
				ImGui::DragFloat3("##Offset", &pairs[i].Offset.x, 0.5f, -360.0f, 360.0f, "%.1f", ImGuiSliderFlags_AlwaysClamp);
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("How this library joint turns so the library stands like the model at rest: degrees about the library model's fixed axes, X, then Y, then Z. Joints below it turn along.");
				RecordFinishedEdit();
				ImGui::TableSetColumnIndex(3);
				if (ImGui::SmallButton("x"))
					removed = i;
				ImGui::PopID();
			}
			ImGui::EndTable();
		}
		DrawListFooter(removed, "Add Pair", AnimationClipLibrary::MaxJoints);
	}

	void AnimationJointMapPanel::DrawReport()
	{
		const Report* report = GetReport();
		if (!report)
		{
			ImGui::TextDisabled("Name both models to see what matches.");
			return;
		}
		ImGui::Text("%zu joints of the model are mapped.", report->Map.MappedCount());
		if (!report->UnmatchedBones.empty())
		{
			ImGui::TextColored(EditorColors::Warning(), "Humanoid bones without a match:");
			ImGui::SameLine();
			ImGui::TextWrapped("%s", fmt::format("{}", fmt::join(report->UnmatchedBones, ", ")).c_str());
		}
		for (const std::string& warning : report->Warnings)
			ImGui::TextColored(EditorColors::Warning(), "%s", warning.c_str());
	}

}
