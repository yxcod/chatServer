<script setup lang="ts">
import { computed, ref } from 'vue'
import { date } from './api'
const props = defineProps<{ data: { at: number; count: number }[]; bars?: boolean }>()
const index = ref<number>()
const max = computed(() => Math.max(...props.data.map((d) => d.count), 1))
const points = computed(() =>
  props.data.map((d, i) => ({
    ...d,
    x: props.bars
      ? ((i + 0.5) * 500) / 7
      : props.data.length === 1
        ? 250
        : (i * 500) / (props.data.length - 1),
    y: 149 - (d.count * 130) / max.value,
  })),
)
const hover = computed(() => points.value[index.value ?? -1])
</script>
<template>
  <div class="chart" @mouseleave="index = undefined">
    <div v-if="!data.length" class="empty">等待第一次采样</div>
    <svg
      v-else
      viewBox="0 0 500 180"
      width="100%"
      role="img"
      :aria-label="bars ? '七日新增用户' : '在线人数趋势'"
    >
      <defs>
        <linearGradient id="shade" x1="0" y1="0" x2="0" y2="1">
          <stop stop-color="#12b397" stop-opacity=".25" />
          <stop offset="1" stop-color="#12b397" stop-opacity="0" />
        </linearGradient>
      </defs>
      <path
        v-for="i in 4"
        :key="i"
        :d="'M0 ' + (149 - (i - 1) * 43) + 'h500'"
        stroke="#e8edf2"
        stroke-dasharray="5 4"
      />
      <template v-if="!bars">
        <path
          v-if="points.length > 1"
          :d="'M0 149 L' + points.map((p) => p.x + ' ' + p.y).join(' L') + ' L500 149Z'"
          fill="url(#shade)"
        />
        <polyline
          :points="points.map((p) => p.x + ',' + p.y).join(' ')"
          fill="none"
          stroke="#05977d"
          stroke-width="3"
        />
      </template>
      <g v-for="(p, i) in points" :key="p.at" @mouseenter="index = i">
        <template v-if="bars">
          <rect
            :x="p.x - 16"
            :y="p.y"
            width="32"
            :height="150 - p.y"
            rx="5"
            :fill="i === 6 || i === index ? '#087e70' : '#86d9c8'"
          />
          <text :x="p.x" :y="p.y - 7">{{ p.count }}</text>
        </template>
        <circle v-else-if="i === index || i === points.length - 1" :cx="p.x" :cy="p.y" r="4" fill="#057d6c" />
        <text
          v-if="bars || i === 0 || (points.length > 1 && i === points.length - 1)"
          :x="Math.min(475, Math.max(p.x, 25))"
          y="175"
        >
          {{ bars ? date(p.at).slice(5, 10) : date(p.at).slice(11, 16) }}
        </text>
        <rect
          :x="p.x - 250 / data.length"
          y="0"
          :width="500 / data.length + 2"
          height="150"
          fill="transparent"
        />
      </g>
    </svg>
    <span v-if="hover && !bars" class="tip">{{ date(hover.at).slice(11, 16) }} · {{ hover.count }} 人</span>
  </div>
</template>
