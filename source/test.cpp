#include <atomic>
#include <array>
#include <chrono>
#include <iostream>
#include <thread>
#include <mutex>
#include <random>
#define _USE_MATH_DEFINES
#include <math.h>

#include "nvToolsExt.h"

#include "test.h"

#define TIME_TESTING
#define REJECT_OVERFLOW_EFFECTS

const int NUM_THREADS = 32;

const int MAX_NUM_EFFECTS = 2048;
const int PARTICLES_PER_EFFECT = 64;
#ifndef TIME_TESTING
const int EFFECT_TIME = 2000;
#else 
const int EFFECT_TIME = 2000;
#endif
const float GRAVITY = 50;
const float START_SPEED_MIN = 10.0;
const float START_SPEED_MAX = 50.0;
const float NEW_EFFECT_PROBABILITY = 1.0;

class Particle {
public:
	float x;
	float y;
	float vx;
	float vy;
	bool active = false;

	bool insideWindow() {
		return x > 0.0 && y > 0.0 && x < test::SCREEN_WIDTH&& y < test::SCREEN_HEIGHT;
	}
	Particle() {};
	Particle(float _x, float _y, float _vx, float _vy) : x(_x), y(_y), vx(_vx), vy(_vy), active(true) {}
	~Particle() {}
};


class Effect {
public:
	std::array<Particle, PARTICLES_PER_EFFECT> particles;
	bool active = false;
	int remainingTime;
	int particlesNotOnScreen = 0;
	
	Effect() {}

	void reset() {
		remainingTime = EFFECT_TIME;
		particlesNotOnScreen = 0;
		active = true;
	}

	void process(int delta) {
		remainingTime -= delta;
		for (auto& p : particles) {
			if (p.active) {
				p.x += p.vx * ((float)delta / 1000.0f);
				p.y += p.vy * ((float)delta / 1000.0f);
				p.vy -= GRAVITY * ((float)delta / 1000.0f);
				if (!p.insideWindow()) {
					p.active = false;
					particlesNotOnScreen++;
				}
			}
		}
	}

	bool done() {
		return remainingTime <= 0.0 || particlesNotOnScreen == PARTICLES_PER_EFFECT;
	}

	void end() {
		active = false;
		for (auto& p : particles) {
			if (!p.active)
				continue;
			float r = test::randFloat();
			if (r < NEW_EFFECT_PROBABILITY) {
				test::addEffect(p.x, p.y);
			}
		}
	}
};

void swap(Effect& lhs, Effect& rhs) {
	std::swap(lhs.particles, rhs.particles);
	std::swap(lhs.active, rhs.active);
	std::swap(lhs.remainingTime, rhs.remainingTime);
	std::swap(lhs.particlesNotOnScreen, rhs.particlesNotOnScreen);
}

static std::atomic_int globalTime;
static int globalTimeRead;
static std::atomic_bool workerMustExit = false;

static std::array<Effect, MAX_NUM_EFFECTS> effects;
static std::array<Effect, MAX_NUM_EFFECTS> replacementEffects;

static std::array<std::mutex, MAX_NUM_EFFECTS> updatingMutex;

static std::array<std::thread, NUM_THREADS> threads;

static std::atomic_uint circularIndexMax = 0;
static std::atomic_uint activeEffects = 0;
static std::atomic_uint finishedThreads = 0;

#ifdef TIME_TESTING
static std::array<long, NUM_THREADS> totalTimeMcThread;
static std::array<int, NUM_THREADS> totalFullUpdatesThread;
static std::array<long, NUM_THREADS> totalEffectsThread;
#endif

//return random float form 0.0 to 1.0
float test::randFloat() {
	static std::random_device rd;
	static std::mt19937 e2(rd());
	static std::uniform_real_distribution<float> dist(0.0, 1.0);

	return dist(e2);
}

std::pair<float, float> test::generatePointInRing(float innerRad, float outerRad) {
	float angle = randFloat() * 2.0 * M_PI;
	float radius = innerRad + (outerRad - innerRad) * randFloat();

	return { radius * cos(angle), radius * sin(angle) };
}

void test::addEffect(float x, float y) {
	thread_local Effect replacementEffect;
#ifdef REJECT_OVERFLOW_EFFECTS
	int _activeEffects = activeEffects.fetch_add(1);
	if (_activeEffects >= MAX_NUM_EFFECTS) {
		activeEffects.fetch_sub(1);
		return;
	}
#endif
	int index = circularIndexMax.fetch_add(1);
	index = index % MAX_NUM_EFFECTS;

	for (int p = 0; p < PARTICLES_PER_EFFECT; ++p) {
		auto v = generatePointInRing(START_SPEED_MIN, START_SPEED_MAX);
		replacementEffect.particles[p] = Particle{ x, y, v.first, v.second };
	}
	replacementEffect.reset();
	updatingMutex[index].lock();
	swap(replacementEffect, replacementEffects[index]);
	updatingMutex[index].unlock();
}

void WorkerThread(int threadId)
{
	while (!workerMustExit)
	{
		nvtxRangePush(__FUNCTION__);

		thread_local int lastTime = globalTime.load();
		int time;
		time = globalTime.load(std::memory_order::memory_order_relaxed);

		const int delta = time - lastTime;
		lastTime = time;
		if (delta > 0)
		{
#ifdef TIME_TESTING
			std::chrono::steady_clock::time_point begin = std::chrono::steady_clock::now();
#endif
			for (size_t e = threadId; e < MAX_NUM_EFFECTS; e += NUM_THREADS) {
				if (updatingMutex[e].try_lock()) {
					if (replacementEffects[e].active) {
						effects[e].active = false;
						swap(replacementEffects[e], effects[e]);
					}
					updatingMutex[e].unlock();
				}
				if (effects[e].active && effects[e].remainingTime > 0.0) {
					effects[e].process(delta);
					if (effects[e].done()) {
						activeEffects.fetch_sub(1);
						effects[e].end();
					}
				}
			}
#ifdef TIME_TESTING
			std::chrono::steady_clock::time_point end = std::chrono::steady_clock::now();
			int mcCount = std::chrono::duration_cast<std::chrono::microseconds>(end - begin).count();
			totalFullUpdatesThread[threadId] += 1;
			totalTimeMcThread[threadId] += mcCount;
#endif
		}

		static const int MIN_UPDATE_PERIOD_MS = 1;
		if (delta < MIN_UPDATE_PERIOD_MS)
			std::this_thread::sleep_for(std::chrono::milliseconds(MIN_UPDATE_PERIOD_MS - delta));

		nvtxRangePop();
	}
	finishedThreads.fetch_add(1, std::memory_order::memory_order_relaxed);
}

void test::init(void)
{
#ifdef TIME_TESTING
	for (int t = 0; t < NUM_THREADS; ++t) {
		totalTimeMcThread[t] = 0;
		totalFullUpdatesThread[t] = 0;
		totalEffectsThread[t] = 0;
	}
#endif
	//initialize with MAX NUM of effects for time testing
	for (size_t e = 0; e < MAX_NUM_EFFECTS; ++e) {
		float w = (float)SCREEN_WIDTH * ((float)(e + 1.0) / (float)(MAX_NUM_EFFECTS + 2));
		for (size_t p = 0; p < PARTICLES_PER_EFFECT; ++p) {
			auto v = generatePointInRing(START_SPEED_MIN, START_SPEED_MAX);
			effects[e].particles[p] = Particle{ w, SCREEN_HEIGHT - 5.0, v.first, v.second };
		}
		effects[e].reset();
	}
	circularIndexMax = MAX_NUM_EFFECTS;
	activeEffects = MAX_NUM_EFFECTS;

	for (int t = 0; t < NUM_THREADS; ++t) {
		threads[t] = std::thread(WorkerThread, t);
		threads[t].detach();// Glut + MSVC = join hangs in atexit()
	} 
}

void test::term(void)
{
	// some code
	workerMustExit = true;

	while (finishedThreads.load() < NUM_THREADS) {
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	}

#ifdef TIME_TESTING
	long totalTimeMc = 0;
	int totalFullUpdates = 0;
	int totalEffects = 0;
	for (int t = 0; t < NUM_THREADS; ++t) {
		totalTimeMc += totalTimeMcThread[t];
		totalFullUpdates += totalFullUpdatesThread[t];
		totalEffects += totalEffectsThread[t];
	}
	std::cout << std::endl << "Average time [mc]:  " << (float)totalTimeMc / (float)totalFullUpdates << std::endl;
	std::cout << "Total time [mc]:  " << (float)totalTimeMc << std::endl;
	std::cout << "Total updates:  " << (float)totalFullUpdates << std::endl;
	std::cout << "Average num effects: " << totalEffects / totalFullUpdates << std::endl;
#endif

	// some code
}

void test::render(void)
{
	// some code

	for (size_t e = 0; e < MAX_NUM_EFFECTS; ++e) {
		if (effects[e].active) {
			for (size_t p = 0; p < PARTICLES_PER_EFFECT; ++p) {
				Particle particle = effects[e].particles[p];
				if (particle.active) {
					float nt = (float)(e % NUM_THREADS) / (float)(NUM_THREADS);
					platform::drawPoint(particle.x, particle.y, nt, 0.0, 1.0 - nt, 1.0);
				}
			}
		}
	}

	// some code
}

void test::update(int dt)
{
	// some code

	globalTime.fetch_add(dt);

	// some code
}

void test::on_click(int x, int y)
{
	y = test::SCREEN_HEIGHT - y;
	addEffect(x, y);
}