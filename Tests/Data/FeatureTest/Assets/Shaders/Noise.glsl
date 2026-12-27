// Value noise in [0, 1].
float Hash(vec2 p)
{
	return fract(sin(dot(p, vec2(12.9898, 78.233))) * 43758.5453);
}

float ValueNoise(vec2 p)
{
	vec2 cell = floor(p);
	vec2 f = smoothstep(0.0, 1.0, fract(p));
	return mix(mix(Hash(cell), Hash(cell + vec2(1, 0)), f.x), mix(Hash(cell + vec2(0, 1)), Hash(cell + vec2(1, 1)), f.x), f.y);
}
