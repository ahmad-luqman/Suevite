"""Synthesizes the game's sounds."""

import math
import random
import struct
import wave

RATE = 32000


def save(path, samples, loud=0.8):
	peak = max(abs(sample) for sample in samples) or 1
	path.parent.mkdir(parents=True, exist_ok=True)
	with wave.open(str(path), "wb") as file:
		file.setnchannels(1)
		file.setsampwidth(2)
		file.setframerate(RATE)
		file.writeframes(b"".join(struct.pack("<h", int(sample / peak * loud * 32767)) for sample in samples))


def tone(seconds, pitch, decay=6.0, harmonics=((1, 1.0), (2, 0.35), (3, 0.12)), attack=0.004):
	"""pitch: Hz, or a function of the seconds."""
	samples, phase = [], 0.0
	count = int(seconds * RATE)
	for i in range(count):
		t = i / RATE
		phase += (pitch(t) if callable(pitch) else pitch) / RATE
		level = min(1, t / attack) * math.exp(-decay * t) * min(1, (count - i) / 200)
		samples.append(level * sum(volume * math.sin(2 * math.pi * phase * n) for n, volume in harmonics))
	return samples


def noise(seconds, decay, soft=0.3, seed=1, rise=0.002):
	"""Noise through a one-pole low pass; soft near 0 is dull, near 1 is bright."""
	dice, last, samples = random.Random(seed), 0.0, []
	count = int(seconds * RATE)
	for i in range(count):
		t = i / RATE
		last += (soft(t) if callable(soft) else soft) * (dice.uniform(-1, 1) - last)
		samples.append(last * min(1, t / rise) * math.exp(-decay * t) * min(1, (count - i) / 200))
	return samples


def mix(*parts):
	"""Parts are (start in seconds, volume, samples)."""
	length = max(int(start * RATE) + len(samples) for start, _, samples in parts)
	result = [0.0] * length
	for start, volume, samples in parts:
		offset = int(start * RATE)
		for i, sample in enumerate(samples):
			result[offset + i] += volume * sample
	return result


def loop(seconds, make):
	"""A loop without a seam: its end fades over into what came before its start."""
	fade = int(0.1 * RATE)
	count = int(seconds * RATE)
	samples = make(count + fade)
	return [samples[i + fade] if i < count - fade else samples[i + fade] * (count - i) / fade + samples[i - count + fade] * (1 - (count - i) / fade) for i in range(count)]


def rumble(count):
	dice, low, lower, samples = random.Random(5), 0.0, 0.0, []
	for i in range(count):
		low += 0.06 * (dice.uniform(-1, 1) - low)
		lower += 0.01 * (low - lower)
		samples.append((low - lower) * (1 + 0.25 * math.sin(2 * math.pi * 11 * i / RATE)))
	return samples


BELL = ((1, 1.0), (2.76, 0.4), (5.4, 0.15))


def build(folder):
	save(folder / "Coin.wav", mix((0, 0.8, tone(0.08, 988, 8)), (0.06, 1, tone(0.4, 1319, 9, BELL))), 0.55)
	save(folder / "Jump.wav", tone(0.28, lambda t: 260 + 1500 * t, 7, ((1, 1), (2, 0.25))), 0.6)
	save(folder / "Land.wav", mix((0, 1, tone(0.16, lambda t: 150 - 400 * t, 24)), (0, 0.5, noise(0.1, 40, 0.3))), 0.7)
	save(folder / "Knock.wav", mix((0, 1, tone(0.14, 210, 30, ((1, 1), (2.3, 0.6), (3.9, 0.3)))), (0, 0.5, noise(0.06, 70, 0.6))), 0.75)
	save(folder / "Smash.wav", mix((0, 1, noise(0.4, 11, 0.5)), (0, 0.8, tone(0.2, 120, 18)), (0.05, 0.6, noise(0.25, 16, 0.8, 3))), 0.8)
	save(folder / "Boost.wav", mix((0, 0.8, noise(0.8, 3.5, lambda t: 0.08 + 0.7 * t, 2, 0.08)), (0, 0.5, tone(0.7, lambda t: 200 + 700 * t, 3.5))), 0.65)
	save(folder / "Spring.wav", tone(0.5, lambda t: 240 + 700 * t + 60 * math.sin(2 * math.pi * 18 * t), 5, ((1, 1), (2, 0.5), (3, 0.3))), 0.65)
	save(folder / "Fall.wav", tone(0.8, lambda t: 780 - 760 * t, 2.2, ((1, 1), (2, 0.2))), 0.5)
	save(folder / "Checkpoint.wav", mix(*((i * 0.09, 0.8, tone(0.6, pitch, 6, BELL)) for i, pitch in enumerate((659, 784, 988)))), 0.55)
	save(folder / "Count.wav", tone(0.18, 523, 12), 0.55)
	save(folder / "Go.wav", mix((0, 1, tone(0.5, 1047, 5)), (0, 0.6, tone(0.5, 784, 5))), 0.6)
	save(folder / "Star.wav", mix((0, 1, tone(0.7, 1319, 5, BELL)), (0.05, 0.7, tone(0.6, 1976, 6, BELL))), 0.55)
	save(folder / "Finish.wav", mix(*((start, 0.8, tone(length, pitch, 3.5, ((1, 1), (2, 0.5), (3, 0.25), (4, 0.1)))) for start, length, pitch in (
		(0, 0.3, 523), (0.13, 0.3, 659), (0.26, 0.3, 784), (0.4, 1.3, 1047), (0.4, 1.3, 784), (0.4, 1.3, 659)))), 0.65)
	save(folder / "Click.wav", tone(0.07, 880, 40), 0.5)
	save(folder / "Buy.wav", mix(*((i * 0.07, 0.8, tone(0.5, pitch, 7, BELL)) for i, pitch in enumerate((784, 988, 1175, 1568)))), 0.55)
	save(folder / "Deny.wav", mix((0, 1, tone(0.14, 196, 8, ((1, 1), (3, 0.3)))), (0.13, 1, tone(0.22, 156, 8, ((1, 1), (3, 0.3))))), 0.55)
	save(folder / "Roll.wav", loop(2.0, rumble), 0.7)
