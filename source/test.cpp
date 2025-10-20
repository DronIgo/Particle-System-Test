
#include <thread>
#include <mutex>
#include <atomic>
#include <array>
#include <random>
#define _USE_MATH_DEFINES
#include <math.h>

#include "./nvToolsExt.h"

#include "test.h"


// Just some hints on implementation
// You could remove all of them

const int MAX_NUM_EFFECTS = 2048;
const int PARTICLES_PER_EFFECT = 64;
const float EFFECT_TIME = 2.0;
const float GRAVITY = 9.8;
const float START_SPEED_MIN = 10.0;
const float START_SPEED_MAX = 50.0;
const float NEW_EFFECT_PROBABILITY = 0.01;

static std::atomic_int globalTime;
static std::atomic_bool workerMustExit = false;
static std::array<std::pair<float, float>, MAX_NUM_EFFECTS * PARTICLES_PER_EFFECT> particles;
static std::array<std::pair<float, float>, MAX_NUM_EFFECTS* PARTICLES_PER_EFFECT> velocities;
static std::array<float, MAX_NUM_EFFECTS* PARTICLES_PER_EFFECT> remainingTime;
static std::array<std::atomic_bool, MAX_NUM_EFFECTS> updating;
static std::atomic_int circularIndex = 0;

//return random float form 0.0 to 1.0
float randFloat() {
	static std::random_device rd;
	static std::mt19937 e2(rd());
	static std::uniform_real_distribution<float> dist(0.0, 1.0);

	return dist(e2);
}

std::pair<float, float> generatePointInRing(float innerRad, float outerRad) {
	float angle = randFloat() * 2.0 * M_PI;
	float radius = innerRad + (outerRad - innerRad) * randFloat();

	return { radius * cos(angle), radius * sin(angle) };
}

void addEffect(float x, float y) {
	int index = circularIndex.fetch_add(1);
	index = index % 64;
	updating[index].store(true);
	for (int p = 0; p < PARTICLES_PER_EFFECT; ++p) {
		particles[index * PARTICLES_PER_EFFECT + p] = { x, y };
		velocities[index * PARTICLES_PER_EFFECT + p] = generatePointInRing(START_SPEED_MIN, START_SPEED_MAX);
		remainingTime[index * PARTICLES_PER_EFFECT + p] = EFFECT_TIME;
	}
	updating[index].store(false);
}

void WorkerThread(void)
{
	while (!workerMustExit)
	{
		nvtxRangePush(__FUNCTION__);

		static int lastTime = 0;
		const int time = globalTime.load();
		const int delta = time - lastTime;
		lastTime = time;

		if (delta > 0)
		{
			for (size_t i = 0; i < MAX_NUM_EFFECTS; ++i) {
				if (!updating[i].load()) {
					for (size_t p = 0; p < PARTICLES_PER_EFFECT; ++p) {
						size_t pIdx = i * PARTICLES_PER_EFFECT + p;
						if (remainingTime[pIdx] > 0.0 && particles[pIdx].first > 0) {
							particles[pIdx].first += velocities[pIdx].first * ((float)delta / 1000.0f);
							particles[pIdx].second += velocities[pIdx].second * ((float)delta / 1000.0f);
							velocities[pIdx].second -= GRAVITY * ((float)delta / 1000.0f);
							remainingTime[pIdx] -= (float)delta / 1000.0f;
							if (remainingTime[pIdx] <= 0.0) {
								float r = randFloat();
								float x = particles[pIdx].first;
								float y = particles[pIdx].second;
								if (r < NEW_EFFECT_PROBABILITY) {
									addEffect(x, y);
								}
								particles[pIdx] = { -1.0, -1.0 };
							}
						}
					}
				}
			}
		}

		static const int MIN_UPDATE_PERIOD_MS = 10;
		if (delta < MIN_UPDATE_PERIOD_MS)
			std::this_thread::sleep_for(std::chrono::milliseconds(MIN_UPDATE_PERIOD_MS - delta));

		nvtxRangePop();
	}
}

void RenderThread() {
	while (!workerMustExit)
	{
		nvtxRangePush(__FUNCTION__);
		test::render();
		nvtxRangePop();
	}
}

void test::init(void)
{
	// some code
	for (size_t p = 0; p < MAX_NUM_EFFECTS * PARTICLES_PER_EFFECT; ++p) {
		particles[p] = { -1.0, -1.0 };
		velocities[p] = { 0.0, 0.0 };
		remainingTime[p] = 0.0;
	}

	for (size_t e = 0; e < MAX_NUM_EFFECTS; ++e) {
		updating[e].store(false);
	}

	std::thread workerThread(WorkerThread);
	workerThread.detach(); // Glut + MSVC = join hangs in atexit()

	std::thread renderThread(RenderThread);
	renderThread.detach();
	// some code
}

void test::term(void)
{
	// some code

	workerMustExit = true;

	// some code
}

void test::render(void)
{
	// some code

	for (size_t e = 0; e < MAX_NUM_EFFECTS; ++e) {
		for (size_t p = 0; p < PARTICLES_PER_EFFECT; ++p) {
			std::pair<float, float> particle = particles[e * PARTICLES_PER_EFFECT + p];
			platform::drawPoint(particle.first, particle.second, 1.0, 1.0, 0.0, 1.0);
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