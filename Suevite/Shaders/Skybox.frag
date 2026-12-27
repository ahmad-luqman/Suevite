#version 450
#include "Common.glsl"

layout(set = 0, binding = 9) uniform sampler u_LinearSampler;
#include "FogApply.glsl"
layout(set = 0, binding = 12) uniform textureCube u_EnvironmentMap;

layout(location = 0) in vec3 v_Direction;
layout(location = 0) out vec4 o_Color;

void main()
{
	vec3 direction = RotateY(normalize(v_Direction), -u_View.EnvironmentParams.x);
	vec3 color = textureLod(samplerCube(u_EnvironmentMap, u_LinearSampler), direction, 0.0).rgb;
	color *= u_View.AmbientColor.w;
	if (HasFog())
	{
		// The background is at the far plane. A hidden one is drawn for its fog alone.
		vec3 position = (u_View.InverseView * vec4(FogViewPoint(gl_FragCoord.xy / u_View.ViewportSize.xy, u_View.CameraClip.y), 1.0)).xyz;
		vec4 fog = EvaluateFog(position, gl_FragCoord.xy) * u_View.FogLimits.y;
		color = color * (u_View.FogLimits.w * (1.0 - fog.a)) + fog.rgb;
	}
	o_Color = vec4(color, 1.0);
}
