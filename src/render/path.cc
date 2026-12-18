// Copyright 2023 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/render/path.h"

#include <optional>
#include <utility>

#include "skity/graphic/path_builder.hpp"
#include "skity/graphic/path_op.hpp"
#include "src/render/skity_util.h"

namespace lynx {
namespace animax {
namespace {
static skity::PathOp::Op ConvertToSkityPathOp(PathOp op) {
  switch (op) {
    case PathOp::kDifference:
      return skity::PathOp::Op::kDifference;
    case PathOp::kUnion:
      return skity::PathOp::Op::kUnion;
    case PathOp::kIntersect:
      return skity::PathOp::Op::kIntersect;
    case PathOp::kXor:
      return skity::PathOp::Op::kXor;
    default:
      return skity::PathOp::Op::kDifference;
  }
}
}  // namespace

struct Path::Storage {
  skity::PathBuilder builder;
  std::optional<skity::Path> snapshot;
};

Path::Path() : storage_(std::make_unique<Storage>()) {}
Path::Path(skity::Path path) : Path() {
  storage_->builder = skity::PathBuilder(std::move(path));
}
Path::~Path() = default;

skity::Path const &Path::GetPath() const {
  if (!storage_->snapshot) {
    storage_->snapshot.emplace(storage_->builder.Snapshot());
  }
  return *storage_->snapshot;
}

skity::PathBuilder &Path::Edit() {
  storage_->snapshot.reset();
  return storage_->builder;
}

void Path::Set(Path &path) {
  Reset();
  AddPath(path);
  storage_->builder.SetFillType(path.storage_->builder.GetFillType());
}

void Path::SetFillType(PathFillType type) {
  if (type == PathFillType::kWinding) {
    Edit().SetFillType(skity::Path::PathFillType::kWinding);
  } else {
    Edit().SetFillType(skity::Path::PathFillType::kEvenOdd);
  }
}

void Path::MoveTo(float x, float y) { Edit().MoveTo(x, y); }

void Path::CubicTo(float x1, float y1, float x2, float y2, float x3, float y3) {
  Edit().CubicTo(x1, y1, x2, y2, x3, y3);
}

void Path::LineTo(float x, float y) { Edit().LineTo(x, y); }

void Path::Reset() { Edit().Reset(); }

void Path::AddPath(Path &path, Matrix &matrix) {
  if (IsEmpty()) {
    // FIXME: FillType is changed when first path is added
    Edit().SetFillType(path.storage_->builder.GetFillType());
  }

  if (matrix.IsIdentity()) {
    AddPath(path);
  } else {
    storage_->builder.AddPath(path.GetPath(), matrix.GetMatrix());
    storage_->snapshot.reset();
  }
}

void Path::AddPath(Path &path) {
  // When appending to ourselves, keep the source snapshot alive until consumed.
  storage_->builder.AddPath(path.GetPath());
  storage_->snapshot.reset();
}

void Path::ComputeBounds(RectF &out_bounds, bool exact) const {
  auto rect = storage_->builder.GetBounds();

  out_bounds.Set(rect.Left(), rect.Top(), rect.Right(), rect.Bottom());
}

void Path::Transform(Matrix &matrix) { Edit().Transform(matrix.GetMatrix()); }

void Path::Offset(float x, float y) {
  auto matrix = skity::Matrix::Translate(x, y);
  Edit().Transform(matrix);
}

void Path::ArcTo(const RectF &oval, float start_angle, float sweep_angle,
                 bool force_move_to) {
  auto rect = SkityUtil::MakeSkityRect(oval);

  Edit().ArcTo(rect, start_angle, sweep_angle, force_move_to);
}

void Path::Op(Path &path1, Path &path2, PathOp op) {
  Reset();
  skity::Path result;

  if (op == PathOp::kReverseDifference) {
    skity::PathOp::Execute(path2.GetPath(), path1.GetPath(),
                           skity::PathOp::Op::kDifference, &result);
  } else {
    skity::PathOp::Execute(path1.GetPath(), path2.GetPath(),
                           ConvertToSkityPathOp(op), &result);
  }
  Edit() = skity::PathBuilder(std::move(result));
}

void Path::Close() { Edit().Close(); }

void Path::AddOval(const RectF &oval, PathDirection dir) {
  auto rect = SkityUtil::MakeSkityRect(oval);

  Edit().AddOval(rect, dir == PathDirection::kCW
                           ? skity::Path::Direction::kCW
                           : skity::Path::Direction::kCCW);
}

bool Path::IsEmpty() const { return storage_->builder.IsEmpty(); }

std::unique_ptr<Value> Path::Copy() const {
  return ValueFactory::Make<Path>(storage_->builder.Snapshot());
}

}  // namespace animax
}  // namespace lynx
