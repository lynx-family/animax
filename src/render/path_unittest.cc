// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/render/path.h"

#include "gtest/gtest.h"
#include "skity/graphic/path.hpp"
#include "src/render/path_measure.h"

namespace lynx::animax {
namespace {

TEST(RenderPathTest, DrawingAndMeasuringKeepIndependentGeometryAfterEdit) {
  Path path;
  path.MoveTo(0, 0);
  path.LineTo(3, 4);
  PathMeasure measure;
  measure.SetPath(path, false);
  auto copy = path.Copy();
  const auto& drawn = static_cast<const Path&>(*copy).GetPath();

  path.Offset(10, 20);
  path.LineTo(13, 6);
  EXPECT_EQ(drawn.CountPoints(), 2u);
  EXPECT_EQ(drawn.GetPoint2D(1), (skity::Vec2{3, 4}));
  EXPECT_EQ(path.GetPath().GetPoint2D(1), (skity::Vec2{13, 24}));
  PointF sample(9, 9, 9);
  ASSERT_TRUE(measure.GetPosTan(2.5f, &sample));
  EXPECT_TRUE(sample.Equals(1.5f, 2.f, 0.f));
  measure.SetPath(path, false);
  EXPECT_FLOAT_EQ(measure.GetLength(), 23.f);
}

TEST(RenderPathTest, SegmentAppendsAfterReadAndAcrossContours) {
  Path source;
  source.MoveTo(0, 0);
  source.LineTo(10, 0);
  source.MoveTo(20, 0);
  source.LineTo(30, 0);
  PathMeasure measure;
  measure.SetPath(source, false);
  Path dst;
  ASSERT_TRUE(measure.GetSegment(2, 8, dst, true));
  EXPECT_EQ(dst.GetPath().CountPoints(), 2u);
  ASSERT_TRUE(measure.NextContour());
  ASSERT_TRUE(measure.GetSegment(0, 5, dst, true));
  const auto& path = dst.GetPath();
  ASSERT_EQ(path.CountPoints(), 4u);
  EXPECT_EQ(path.GetPoint2D(0), (skity::Vec2{2, 0}));
  EXPECT_EQ(path.GetPoint2D(3), (skity::Vec2{25, 0}));
  dst.Reset();
  EXPECT_TRUE(dst.GetPath().IsEmpty());
}

TEST(RenderPathTest, AppendPreservesFillRulesAndSupportsSelfAppend) {
  Path source;
  source.SetFillType(PathFillType::kEvenOdd);
  source.MoveTo(1, 2);
  source.LineTo(3, 4);
  Path dst;
  dst.AddPath(source);
  EXPECT_EQ(dst.GetPath().GetFillType(), skity::Path::PathFillType::kWinding);
  dst.Reset();
  Matrix matrix;
  matrix.PreTranslate(5, 0, 0);
  dst.AddPath(source, matrix);
  EXPECT_EQ(dst.GetPath().GetFillType(), skity::Path::PathFillType::kEvenOdd);
  dst.AddPath(dst, matrix);
  ASSERT_EQ(dst.GetPath().CountPoints(), 4u);
  EXPECT_EQ(dst.GetPath().GetPoint2D(3), (skity::Vec2{13, 4}));
  dst.Set(source);
  EXPECT_EQ(dst.GetPath(), source.GetPath());
}

TEST(RenderPathTest, ReverseDifferenceReplacesPreviouslyReadResult) {
  Path left, right, result;
  left.AddOval({0, 0, 10, 10}, PathDirection::kCW);
  right.AddOval({20, 0, 30, 10}, PathDirection::kCW);
  result.Set(left);
  EXPECT_FALSE(result.GetPath().IsEmpty());
  result.Op(left, right, PathOp::kReverseDifference);
  RectF bounds;
  result.ComputeBounds(bounds, false);
  EXPECT_FLOAT_EQ(bounds.GetLeft(), 20);
  EXPECT_FLOAT_EQ(bounds.GetRight(), 30);
  EXPECT_FLOAT_EQ(result.GetPath().GetBounds().Left(), 20);
}

}  // namespace
}  // namespace lynx::animax
