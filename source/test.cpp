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

// enable time measurement
//#define TIME_TESTING

// start the programm with NUM_MAX of explosions (usefull for testing and time experiments)
//#define INIT_WITH_MAX_EXPLOSIONS

// defines a policy for what to do if we want to add another explosion while already having max amount active
// DISCARD_OVERFLOW - the extra explosion is discarded and not added to the screen (even if we press mouse button)
// DISCARD_FIRST - we remove active effect which was added the earliest and replace it with new effect
enum class OverflowPolicy {
	DISCARD_OVERFLOW,
	DISCARD_FIRST
};
const OverflowPolicy overflowPolicy = OverflowPolicy::DISCARD_OVERFLOW;

const int NUM_THREADS = 64;

const int NUM_MAX_EXPLOSIONS = 2048;
const int PARTICLES_PER_EXPLOSION = 64;
const int TIME_PARTICLE_DISSAPEAR = 2000;
const float NEW_EXPLOSION_PROBABILITY = 0.01;

const float GRAVITY = 50;
const float START_SPEED_MIN = 10.0;
const float START_SPEED_MAX = 50.0;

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


class Explosion {
public:
	std::array<Particle, PARTICLES_PER_EXPLOSION> particles;
	bool active = false;
	int remainingTime;
	int particlesNotOnScreen = 0;
	
	Explosion() {}

	void reset() {
		remainingTime = TIME_PARTICLE_DISSAPEAR;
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
		return remainingTime <= 0.0 || particlesNotOnScreen == PARTICLES_PER_EXPLOSION;
	}

	void end() {
		active = false;
		for (auto& p : particles) {
			if (!p.active)
				continue;
			float r = test::randFloat();
			if (r < NEW_EXPLOSION_PROBABILITY) {
				test::addExplosion(p.x, p.y);
			}
		}
	}
};

void swap(Explosion& lhs, Explosion& rhs) {
	std::swap(lhs.particles, rhs.particles);
	std::swap(lhs.active, rhs.active);
	std::swap(lhs.remainingTime, rhs.remainingTime);
	std::swap(lhs.particlesNotOnScreen, rhs.particlesNotOnScreen);
}

static std::atomic_int globalTime;
static int globalTimeRead;
static std::atomic_bool workerMustExit = false;

static std::array<Explosion, NUM_MAX_EXPLOSIONS> explosions;
//instead of replacing explosion directly we put them in the queue protected with the mutex
//and then pull them from the worker thread
static std::array<Explosion, NUM_MAX_EXPLOSIONS> explosionsQueue;
static std::array<std::mutex, NUM_MAX_EXPLOSIONS> updatingMutex;

static std::array<std::thread, NUM_THREADS> threads;
static std::atomic_uint finishedThreads = 0;

//only used if overflowPolicy is DISCARD_OVERFLOW
const int INDICES_BUFFER_LENGTH = NUM_MAX_EXPLOSIONS * 2;

//circular buffer of indecies of cells in explosions array that do not contain an active explosion
static std::array<std::atomic_int, INDICES_BUFFER_LENGTH> freeIndices;
//we use two pointers to indicate how many free cells we have
//each time we free a cell (explosion dissapears) 
//we store it's index in freeIndices[freePointer % NUM_MAX_EXPLOSIONS] and increase freePointer
static std::atomic_uint freePointer = 0;
//each time we create new explosion we take free index from freeIndices[takePointer++]
static std::atomic_uint takePointer = 0;

//only used if overflowPolicy is DISCARD_FIRST
//we implement FIFO policy using round-robin
static std::atomic_uint circularIndex = 0;



#ifdef TIME_TESTING
static std::array<long, NUM_THREADS> totalTimeMcThread;
static std::array<int, NUM_THREADS> totalFullUpdatesThread;
static std::array<long, NUM_THREADS> totalExplosionsThread;
#endif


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

void test::addExplosion(float x, float y) {
	thread_local Explosion replacementExplosion;
	int index;
	if (overflowPolicy == OverflowPolicy::DISCARD_OVERFLOW) {
		int _takePointer = takePointer.fetch_add(1);
		int takeIdx = _takePointer % NUM_MAX_EXPLOSIONS;
		index = freeIndices[takeIdx].load();
		if (index == -1) {
			takePointer.fetch_sub(1);
			return;
		}
		freeIndices[takeIdx].store(-1);
	}
	else {
		index = circularIndex.fetch_add(1);
		index = index % NUM_MAX_EXPLOSIONS;
	}

	for (int p = 0; p < PARTICLES_PER_EXPLOSION; ++p) {
		auto v = generatePointInRing(START_SPEED_MIN, START_SPEED_MAX);
		replacementExplosion.particles[p] = Particle{ x, y, v.first, v.second };
	}
	replacementExplosion.reset();
	updatingMutex[index].lock();
	swap(replacementExplosion, explosionsQueue[index]);
	updatingMutex[index].unlock();
}

//each WorkerThread iterates over the whole array of explosions only processing one of each NUM_THREADS cells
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
			for (size_t e = threadId; e < NUM_MAX_EXPLOSIONS; e += NUM_THREADS) {
				if (updatingMutex[e].try_lock()) {
					if (explosionsQueue[e].active) {
						explosions[e].active = false;
						swap(explosionsQueue[e], explosions[e]);
					}
					updatingMutex[e].unlock();
				}
				if (explosions[e].active && explosions[e].remainingTime > 0.0) {
					explosions[e].process(delta);
					if (explosions[e].done()) {
						if (overflowPolicy == OverflowPolicy::DISCARD_OVERFLOW) {
							int _freePointer = freePointer.fetch_add(1);
							int freeIdx = _freePointer % NUM_MAX_EXPLOSIONS;
							freeIndices[freeIdx].store(e);
						}
						explosions[e].end();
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
	if (overflowPolicy == OverflowPolicy::DISCARD_OVERFLOW) {
		for (int e = 0; e < NUM_MAX_EXPLOSIONS; ++e) {
			freeIndices[e] = e;
		}
		freePointer.fetch_add(NUM_MAX_EXPLOSIONS);
	}

#ifdef TIME_TESTING
	for (int t = 0; t < NUM_THREADS; ++t) {
		totalTimeMcThread[t] = 0;
		totalFullUpdatesThread[t] = 0;
		totalExplosionsThread[t] = 0;
	}
#endif
#ifdef INIT_WITH_MAX_EXPLOSIONS
	//initialize with MAX NUM of explosions - usefull for time testing
	for (size_t e = 0; e < NUM_MAX_EXPLOSIONS; ++e) {
		float w = (float)SCREEN_WIDTH * ((float)(e + 1.0) / (float)(NUM_MAX_EXPLOSIONS + 2));
		for (size_t p = 0; p < PARTICLES_PER_EXPLOSION; ++p) {
			auto v = generatePointInRing(START_SPEED_MIN, START_SPEED_MAX);
			explosions[e].particles[p] = Particle{ w, SCREEN_HEIGHT - 5.0, v.first, v.second };
		}
		explosions[e].reset();
	}
	if (overflowPolicy == OverflowPolicy::DISCARD_OVERFLOW) {
		for (int e = 0; e < NUM_MAX_EXPLOSIONS; ++e) {
			freeIndices[e] = -1;
		}
		takePointer.fetch_add(NUM_MAX_EXPLOSIONS);
	}
	else
		circularIndex = NUM_MAX_EXPLOSIONS;
#endif
	for (int t = 0; t < NUM_THREADS; ++t) {
		threads[t] = std::thread(WorkerThread, t);
		threads[t].detach();// Glut + MSVC = join hangs in atexit()
	} 
}

void test::term(void)
{
	workerMustExit = true;

	while (finishedThreads.load() < NUM_THREADS) {
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	}

#ifdef TIME_TESTING
	long totalTimeMc = 0;
	int totalFullUpdates = 0;
	int totalExplosions = 0;
	for (int t = 0; t < NUM_THREADS; ++t) {
		totalTimeMc += totalTimeMcThread[t];
		totalFullUpdates += totalFullUpdatesThread[t];
		totalExplosions += totalExplosionsThread[t];
	}
	std::cout << std::endl << "Average time [mc]:  " << (float)totalTimeMc / (float)totalFullUpdates << std::endl;
	std::cout << "Total time [mc]:  " << (float)totalTimeMc << std::endl;
	std::cout << "Total updates:  " << (float)totalFullUpdates << std::endl;
	std::cout << "Average num explosions: " << totalExplosions / totalFullUpdates << std::endl;
#endif
}

void test::render(void)
{
	for (size_t e = 0; e < NUM_MAX_EXPLOSIONS; ++e) {
		if (explosions[e].active) {
			for (size_t p = 0; p < PARTICLES_PER_EXPLOSION; ++p) {
				Particle particle = explosions[e].particles[p];
				if (particle.active) {
					float nt = (float)(e % NUM_THREADS) / (float)(NUM_THREADS);
					platform::drawPoint(particle.x, particle.y, nt, 0.0, 1.0 - nt, 1.0);
				}
			}
		}
	}
}

void test::update(int dt)
{
	globalTime.fetch_add(dt);
}

void test::on_click(int x, int y)
{
	y = test::SCREEN_HEIGHT - y;
	addExplosion(x, y);
}